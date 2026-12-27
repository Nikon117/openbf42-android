#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Enumerate real menu rows and run one Android mod_test process per entry.

The data root on the device contains Mods/. The directory with mod_test
also contains libopenbf42_fhsw.so for a FHSW run. Supply a distinct test
root per worker when parallelizing. No APK or game data is installed.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import re
import shlex
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from queue import Empty, Queue

def entry_result(text, code, level, mode):
    if code or "FAIL " in text:
        return None
    found = re.search(r"^PASS (\S+) (\S+) (\w+) models=(\d+) bots=(\d+) moved=(\d+) "
                      r"played=(\d+) ticks=(\d+) script=(\S+)", text, re.MULTILINE)
    if not found or found[2].casefold()!=level.casefold() or found[3]!=mode:
        return None
    if not all(stage in text for stage in ("STAGE world ", "STAGE ready ", "DRAWN ")):
        return None
    if int(found[7])<=0 or (mode!="cq" and (int(found[5])<=0 or int(found[6])<=0)):
        return None
    return list(found.groups()[3:])

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--device", required=True)
    ap.add_argument("--binary", required=True, help="Absolute device path of mod_test")
    ap.add_argument("--library-path", help="Device folder holding the matching compatibility library")
    ap.add_argument("--root", action="append", required=True, help="Device data root, repeat for more workers")
    ap.add_argument("--mod", default="FHSW")
    ap.add_argument("--maps", nargs="+", help="Optional subset of menu archive stems")
    ap.add_argument("--steps", type=int, default=1700)
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--output", type=Path, required=True)
    args=ap.parse_args()
    out=args.output
    out.mkdir(exist_ok=True,parents=True)
    lib=args.library_path or args.binary.rpartition("/")[0] or "."
    def run(folder, level, mode):
        cmd=shlex.join(["env", "LD_LIBRARY_PATH="+lib, "OB42_REDEPLOY=1","OB42_EXPECT_PARTICLES=1",
                        args.binary,folder,args.mod,level,mode,str(max(1000,args.steps))])
        try:
            r=subprocess.run(["adb","-s",args.device,"shell",cmd],stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT,timeout=args.timeout)
            return r.returncode,r.stdout.decode("utf-8","replace").replace("\r","")
        except subprocess.TimeoutExpired as e:
            return 124,(e.stdout or b"").decode("utf-8","replace")+"\nFAIL timeout\n"
    jobs=Queue()
    selected={s.casefold() for s in args.maps or []}
    planned=set()
    for mode in ("allied","axis","coop","cq"):
        code,data=run(args.root[0],"list",mode)
        (out/("list-"+mode+".log")).write_text(data,encoding="utf-8")
        levels=re.findall(r"^AVAILABLE (.+) ([01])/([01])$",data,re.MULTILINE)
        if code or not levels:
            raise RuntimeError("Menu enumeration failed for "+mode)
        for level,axis,allied in levels:
            if selected and level.casefold() not in selected:continue
            if mode=="axis" and axis=="0" or mode=="allied" and allied=="0":continue
            if (level,mode) not in planned:
                jobs.put((level,mode));planned.add((level,mode))
    absent=selected-{name.casefold() for name,mode in planned}
    if absent:raise RuntimeError("Map unavailable in this installation: "+", ".join(sorted(absent)))
    print("Entries",len(planned),flush=True)
    def worker(folder):
        rows=[]
        while True:
            try:level,mode=jobs.get_nowait()
            except Empty:return rows
            rc,data=run(folder,level,mode)
            key=hashlib.sha256(level.encode("utf-8")).hexdigest()[:8]
            name=mode+"-"+re.sub("[^a-zA-Z0-9_-]+","_",level)+"-"+key+".log"
            (out/name).write_text(data,encoding="utf-8")
            fields=entry_result(data,rc,level,mode)
            rows.append([level,mode,"PASS" if fields else "FAIL",*(fields or [""]*6),name])
            print(level,mode,rows[-1][2],flush=True)
    with ThreadPoolExecutor(max_workers=len(args.root)) as pool:
        results=[r for group in pool.map(worker,args.root) for r in group]
    with (out/"results.csv").open("w",encoding="utf-8-sig",newline="") as stream:
        writer=csv.writer(stream)
        writer.writerow("level mode status models bots moved played ticks script log".split())
        writer.writerows(sorted(results))
    return int(not planned or len(results)!=len(planned) or any(r[2]!="PASS" for r in results))

if __name__=="__main__":
    sys.exit(main())
