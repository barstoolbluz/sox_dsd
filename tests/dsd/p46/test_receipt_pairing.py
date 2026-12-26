#!/usr/bin/env python3
"""Regression against the two exact October receipts and scoped P45 observations."""
import argparse
import csv
import subprocess
import sys
from pathlib import Path

def main():
    p=argparse.ArgumentParser()
    for key in ('p15','p16','p15-delta','p16-delta','p15-patch04','p16-patch04'):
        p.add_argument('--'+key,required=True,type=Path)
    a=p.parse_args()
    cmd=[sys.executable,str(Path(__file__).with_name('pair-october-receipts.py'))]
    for k,v in vars(a).items():
        if not k.endswith('patch04'):
            cmd += ['--'+k.replace('_','-'),str(v)]
    cmd += ['--p15-patch04',str(a.p15_patch04),'--p16-patch04',str(a.p16_patch04)]
    # First reproduce the actual old failure (old tool lacks the two patch04 options).
    oldcmd=cmd[:-4]
    result=subprocess.run(oldcmd,capture_output=True,text=True)
    if result.returncode:
        raise AssertionError(result.stderr)
    rows=list(csv.DictReader(result.stdout.splitlines(),delimiter='\t'))
    assert len(rows)==18
    assert all(r['output_extent']=='SAME_COUNT' for r in rows)
    assert sum(r['historical_matches_local_P40G']=='True' for r in rows)==15
    assert all(r['historical_matches_local_current']=='False' for r in rows)
    assert sum(r['disposition']=='PRE_EDGE_PROFILE_MIGRATION; NOT_REBASED' for r in rows)==3
    assert sum(r['disposition']=='EDGE_CAUSALITY_SCOPED; NOT_REBASED' for r in rows)==15
    assert sum('conservative' in r['case'] for r in rows)==6
    # A missing exact receipt must not produce even a partial successful table.
    bad=oldcmd.copy()
    bad[bad.index('--p16')+1]=str(a.p16.with_name('absent.json'))
    failure=subprocess.run(bad,capture_output=True,text=True)
    assert failure.returncode and not failure.stdout
    # Patch04 identity must also be checked explicitly by the new tool.
    verified=subprocess.run(cmd,capture_output=True,text=True)
    assert verified.returncode==0,verified.stderr
    assert verified.stdout==result.stdout
    print('PASS 18 exact pairings, 15 P40G matches, 3 pre-edge mismatches; missing receipt rejection')
if __name__=='__main__':
    main()
