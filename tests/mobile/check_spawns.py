#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare every level/target pair with independent Android component-test logs.

Use --primary for the mode originally sampled, --alternate for the isolated
OB42_REQUIRE_TEMPLATES runs and --other for any additional modes tested.
The v26 CSV has one name per row and a pipe-separated final column of maps.
Additional names reported by any active map scan are failures too.
"""
import argparse
import csv
from pathlib import Path
import re
from collections import Counter
from dataclasses import dataclass, field


@dataclass
class Scan:
    models: dict = field(default_factory=dict)
    aliases: dict = field(default_factory=dict)
    empty: set = field(default_factory=set)
    unresolved: set = field(default_factory=set)
    script: str = ""
    issues: list = field(default_factory=list)


def parse_scan(text):
    s = Scan()
    complete = False
    for line in text.splitlines():
        words = line.strip().split()
        if not words:
            continue
        token = words[0]
        if token == "MODEL_VIEW":
            count = int(words[3].split("=", 1)[1])
            if count > 0:
                s.models[words[1]] = count
        elif token == "SPAWN_LINK":
            name, replacement = words[1:3]
            if replacement != "-":
                s.aliases[name] = replacement
            elif name in ("none", "0"):
                s.empty.add(name)
            else:
                s.issues.append("Unexpected empty target " + name)
        elif token in ("UNBOUND", "ABSENT_SPAWN"):
            s.unresolved.add(words[1])
        elif token == "LEVEL_SCRIPT":
            s.script = words[1]
        elif token == "MAP_VIEW":
            complete = bool(re.search(r"\babsent=0\b", line))
        elif token in ("FAIL", "GRAPH_ERROR", "BELT_ERROR", "BELT_INTERSECT", "OUT_OF_RANGE"):
            s.issues.append(line)
    if not complete:
        s.issues.append("No complete MAP_VIEW with absent=0")
    return s


def alternate_targets(text):
    scan = parse_scan(text)
    if scan.issues or scan.unresolved:
        return {}
    result = {}
    for name, nodes, links, source in re.findall(
        r"^ALTERNATE (\S+) (\d+) (\d+) (\S+)", text, re.MULTILINE
    ):
        if int(nodes) and int(links) > 0 and name in scan.models:
            result[name] = (int(nodes), int(links), source)
    return result


def resolve(scan, name, alternate):
    target = scan.aliases.get(name, name)
    if name in scan.unresolved or target in scan.unresolved:
        return target, "unresolved", 0
    if name in scan.empty:
        return "", "empty", 0
    if target in scan.models:
        return target, "loaded" if name == target else "linked", scan.models[target]
    if target in alternate:
        return target, "alternate", alternate[target][0]
    return target, "unverified", 0


def audit(baseline, primary, alternate, other):
    result, issues = [], []
    missing = set()
    for level, scan in list(primary.items()) + list(other.items()):
        missing.update(scan.unresolved)
        issues.extend((level, note) for note in scan.issues)
    for name, levels in baseline.items():
        for level in levels:
            scan = primary.get(level)
            target, status, count = resolve(scan or Scan(), name, alternate.get(level, {}))
            result.append([name, level, scan.script if scan else "", target, status, count])
            if status in ("unresolved", "unverified"):
                issues.append((level, name))
    return result, issues, missing


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--baseline", type=Path, required=True)
    ap.add_argument("--logs", required=True, type=Path)
    ap.add_argument("--primary", default="clean-FHSW-")
    ap.add_argument("--alternate", default="diag27j-FHSW-")
    ap.add_argument("--other", default="verify-FHSW-")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    with args.baseline.open(encoding="utf-8-sig", newline="") as stream:
        entries = csv.reader(stream)
        next(entries)
        baseline = {r[0]: r[-1].split(" | ") for r in entries if r}
    if not baseline:
        ap.error("The reference list is empty")

    def logs(prefix):
        items = {}
        for f in sorted(args.logs.glob(prefix + "*.log")):
            text = f.read_text(encoding="utf-8-sig", errors="replace")
            if text.strip() != "NO_VEHICLE_MODE":
                items[f.stem[len(prefix):]] = parse_scan(text)
        return items

    extra = {}
    suffix = "-cq-alternate.log"
    for f in args.logs.glob(args.alternate + "*" + suffix):
        extra[f.name[len(args.alternate):-len(suffix)]] = alternate_targets(
            f.read_text(encoding="utf-8-sig", errors="replace")
        )
    rows, issues, missing = audit(baseline, logs(args.primary), extra, logs(args.other))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("w", encoding="utf-8-sig", newline="") as stream:
        w = csv.writer(stream)
        w.writerow(["original", "level", "entry", "resolved", "status", "nodes"])
        w.writerows(rows)
    print(len(baseline), "names,", len(rows), "level references,", dict(Counter(r[4] for r in rows)))
    print("Unresolved targets", len(missing), "verification issues", len(issues))
    for note in issues[:30]:
        print(*note)
    return int(bool(missing or issues))


if __name__ == "__main__":
    raise SystemExit(main())
