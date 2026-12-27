#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check real Android vehicle park camera transitions or replay a saved survey log.

The binary and the data directory must already exist on the selected test
device. No application is installed and no game data is copied. Gallery
captures additionally use the optional descriptor-3 stream in mod_test.
"""
import argparse
import math
from pathlib import Path
import re
import shlex
import subprocess


def fields(words):
    return dict(token.split("=", 1) for token in words if "=" in token)


def check(log, hold=0, required=()):
    def require(ok, message):
        if not ok:
            raise ValueError(message)

    advertised, subjects, views, panels, held = {}, {}, {}, {}, {}
    retries = set()
    doors = 0
    for line in log.splitlines():
        w = line.split()
        if not w:
            continue
        require(w[0] not in {"FAIL", "BLOCKED", "NO_DOOR", "NO_RETURN", "NO_SEAT", "OUT_OF_RANGE"}, line)
        if w[0] == "AVAILABLE" and "@" in line:
            require(len(w) == int(w[2]) + 4, line)
            for slot in w[4:]:
                number, owner, _ = slot.split("@")
                key = w[1] + "-" + number
                require(advertised.setdefault(key, owner) == owner, line)
        elif w[0] == "CAM":
            key = w[1]
            data = fields(w[5:])
            require(advertised.get(key) == data["owner"], line)
            require(key not in subjects or key in retries, line)
            retries.discard(key)
            subjects[key] = data
        elif w[0] == "VIEW":
            key, mode = w[1].rsplit("-", 1)
            require(key in subjects and len(w) == 18, line)
            require(0 < float(w[5]) < math.pi and all(math.isfinite(float(x)) for x in w[6:]), line)
            rows = views.setdefault(key, {})
            require(mode not in rows, line)
            rows[mode] = tuple(map(int, w[2:5])) + (float(w[5]),)
        elif w[0] == "PANEL":
            require(w[1] not in panels, line)
            panels[w[1]] = tuple(map(int, w[2:5]))
        elif w[0] == "HELD":
            f = fields(w[2:])
            if f["model"] == f["wanted"] and f["alive"] == "1":
                held[w[1]] = int(f["step"])
        elif w[0] == "DOOR":
            require(w[2] == w[4], line)
            doors += 1
        elif w[0] == "REDEPLOY":
            f = fields(w[2:])
            require(f["from"] != f["to"], line)
            retries.add(w[1])
        elif w[0] == "EYE":
            require(float(fields(w[2:])["delta"]) < .01, line)
        elif w[0] == "SHAKE":
            f = fields(w[3:])
            require(int(f["changes"]) == 0 and f["frames"] == f["return"], line)
    # Some emulator OpenGL drivers write to stderr even while the EGL
    # context is being torn down. The final log line is not a completion API.
    completed = [s for s in log.splitlines() if s.startswith("SURVEY ")]
    require(len(completed) == 1, "Expected exactly one survey completion")
    summary = {k: int(v) for k, v in fields(completed[0].split()).items()}
    require(not retries and summary["missing"] == 0, "Incomplete entries")
    bays = {k.split("-")[0] for k in advertised}
    require(bays and set(required).issubset(bays), "Missing requested bay")
    require(set(views) == set(subjects) == set(advertised), "Incomplete station coverage")
    require(summary["entered"] == len(bays) and summary["seats"] == len(views), "Incorrect case count")
    require(summary["frames"] == sum(map(len, views.values())) == len(panels), "Incomplete draw counts")
    offsets = 0
    for key, states in views.items():
        for name, state in states.items():
            record = panels.get(key + "-" + name)
            require(record is not None, key + " missing draw record")
            require(state[0] or record[0] == 0, key + " interior left in external view")
            if name in ("chase", "front", "flyby"):
                require(not state[0] and state[2] > 0, key + " external view lost the body")
        require({"in", "next", "restored"} <= states.keys(), key + " incomplete camera cycle")
        require(held.get(key, 0) >= hold, key + " insufficient live ticks")
        for mode in ("in", "restored", "back", "steady"):
            if mode in states:
                require(states[mode][:2] == (1, 0), key + " retained an offset")
                require(states[mode][3] == states["in"][3], key + " incorrect FOV after return")
        if subjects[key]["observe"] == "1":
            offsets += 1
            require({"aim", "back", "toggle"} <= states.keys(), key + " missing offset state")
            for mode in ("toggle", "next"):
                require(states[mode][:2] == (1, 1), key + " incorrect camera mode")
            # Flight reserves held look for turning. The camera button
            # still switches to the offset on a co-pilot position.
            if subjects[key]["profile"] != "3":
                require(states["aim"][:2] == (1, 1), key + " missing held view")
                require(all(panels[key+"-"+m] == panels[key+"-next"] for m in ("aim", "toggle")),
                        key + " differing frame/border/mask selection")
    require(offsets == summary["offset"], "Incorrect observation count")
    return dict(**summary, doors=doors)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--log", type=Path, help="Read an existing log instead of running adb")
    ap.add_argument("--device")
    ap.add_argument("--binary", help="Device path to mod_test")
    ap.add_argument("--root", help="Device data directory containing Mods and Training")
    ap.add_argument("--mod", default="FH")
    ap.add_argument("--level", default="Test_Armour")
    ap.add_argument("--side", choices=("allied", "axis"), default="allied")
    ap.add_argument("--bays", nargs="+", default=[])
    ap.add_argument("--hold", type=int, default=47)
    ap.add_argument("--output", type=Path)
    ap.add_argument("--timeout", type=int, default=2400)
    args = ap.parse_args()
    if args.hold < 0 or any(not re.fullmatch(r"[A-Z][0-9]{3}", x) for x in args.bays):
        ap.error("Expected a nonnegative hold time and bay codes such as T003")
    if args.log:
        text = args.log.read_text(encoding="utf-8-sig", errors="replace")
    else:
        if not all((args.device, args.binary, args.root, args.output)):
            ap.error("Supply --log or --device, --binary, --root and --output")
        env = ["OB42_NO_FRAMES", "OB42_WIDE_QA", "OB42_EXTRA_SEATS", "OB42_VERIFY_CYCLE",
               "OB42_VERIFY_RETURN", "OB42_VERIFY_TRANSFER", "OB42_CHECK_EYE", "OB42_ALL_VIEWS",
               "OB42_CHECK_EXTERIOR"]
        command = ["env", *(x+"=1" for x in env), "OB42_SEAT_HOLD="+str(args.hold),
                   "OB42_VIEW_SURVEY="+(" ".join(args.bays) or "*"), args.binary,
                   args.root, args.mod, args.level, args.side, "0", "park"]
        proc = subprocess.run(["adb", "-s", args.device, "shell", shlex.join(command)],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=args.timeout)
        text = proc.stdout.decode("utf8", errors="replace").replace("\r", "")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding="utf8")
        proc.check_returncode()
    print("PASS", check(text, args.hold, args.bays))


if __name__ == "__main__":
    main()