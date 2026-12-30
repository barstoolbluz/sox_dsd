#!/usr/bin/env python3
"""Serial check-dsd step runner: retain complete output and report all failures."""
import json
import pathlib
import re
import shutil
import subprocess
import sys

action, root, *command = sys.argv[1:]
root = pathlib.Path(root)
if action == "init":
    # Only this dedicated subdirectory is owned by the runner.
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
elif action == "run":
    seq = len(list(root.glob("*.json")))
    log = root / f"{seq:03}.log"
    cases = []
    unrun = []
    try:
        with log.open("w") as out, subprocess.Popen(
                command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, errors="replace", close_fds=False) as proc:
            for line in proc.stdout:
                out.write(line)
                print(line, end="", flush=True)
                if re.search(r"(^\s*(FAIL(?:ED)?|UNRUN|SKIP(?:PED)?)\b|\bFAIL(?:ED)?\s*$|\bAssertionError:|\bModuleNotFoundError:)", line):
                    cases.append(line.strip())
                if re.search(r"(^\s*(UNRUN|SKIP(?:PED)?)\b|\bModuleNotFoundError:)",line):
                    unrun.append(line.strip())
            rc = proc.wait()
    except OSError as exc:
        rc = 127
        cases.append(str(exc))
        print(exc, file=sys.stderr)
    (root / f"{seq:03}.json").write_text(json.dumps(
        {"command": command, "rc": rc, "cases": cases, "unrun": unrun, "log": log.name}))
elif action == "summary":
    records = [json.loads(p.read_text()) for p in sorted(root.glob("*.json"))]
    failures = [r for r in records if r["rc"]]
    unrun = [line for r in records for line in r.get("unrun",[])]
    print(f"check-dsd summary: {len(records)} steps, {len(failures)} failed, {len(unrun)} unrun case notices")
    for r in records:
        if not r["rc"]:
            for case in r.get("unrun",[]):
                print(f"  UNRUN (optional): {case}")
    for r in failures:
        print(f"FAIL step (rc={r['rc']}): {' '.join(r['command'])}")
        for case in r["cases"]:
            print(f"  {case}")
        print(f"  Full log: {root / r['log']}")
    sys.exit(bool(failures or not records))
else:
    raise ValueError(action)
