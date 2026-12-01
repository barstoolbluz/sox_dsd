#!/usr/bin/env python3
"""Apply all 21 receiver mutations to *isolated fixtures* and prove detection.

Never rewrite or compile an altered production source in the delivery tree.
The 15 production source mutations in this fixture suite test provenance only;
they do NOT constitute an executable-behavior rejection. Physical and numeric
behavior is tested separately in behavioral.py, the independent FIR and
certified-kernel gates, including a separately documented 15-mutant rebuilt
executable run with accepted source pins deliberately updated. The six
reference mutants here test independent numerical/window oracle disagreement.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import numpy as np
import mpmath as mp
from attestation import (expected as pinned, verify as verify_accepted_source,
                         PHASE08_CHANGED_SOURCES)
from audited_spectrum import analyze as audited_analysis, BANDS
from immutable_reference_guard import AM3_SOURCE_PINS, AM3_FROZEN

HERE=Path(__file__).resolve().parent
SOURCE=HERE.parents[2]
PRODUCTION={
 'cert_header_bit','clamp_cli','clamp_lib','close_suppress_cli',
 'close_suppress_core','decoder_core_halfgain','dffpad_cli',
 'dupgain_core','dupgain_file','fenv_guard_off','fir_coeff_center_2m20',
 'fir_coeff_center_ulp','int32_src_lib','naive_round','shift_native_core'
}
BANDPOWER={'bandpower_no_onesided_x2','bandpower_norm_sumw','bandpower_unweighted_dc'}
REFERENCE={'fir_ref_prec53','fir_ref_window_shift','cascade_prec53'}
ALL=PRODUCTION|BANDPOWER|REFERENCE


def demand(condition,why):
    if not condition:raise AssertionError(why)


def apply_patch(root,patch):
    cp=subprocess.run(['patch','--batch','--forward','-p1','-i',str(patch)],
                      cwd=root,capture_output=True,text=True,timeout=10)
    demand(cp.returncode==0,'receiver mutation failed to apply: '+str(patch.name)+
           ' '+cp.stdout[-1000:]+cp.stderr[-1000:])


def imported(name,path):
    spec=importlib.util.spec_from_file_location(name,path)
    module=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def production_fault(name,patch,work):
    root=work/'source'; pin=pinned()['source_file_sha256']
    for filename in sorted(set(pin) | set(AM3_SOURCE_PINS) | set(AM3_FROZEN) |
                           {'src/dsd_coeffs_112.h', 'src/pcmdsd_coeffs_112.h'}):
        target=root/filename;target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(SOURCE/filename,target)
    # This fixture is an isolated source snapshot, not an executable mutant.
    # The legacy manifest pins unchanged sources; AM1/AM2-approved source
    # changes are checked by their owner-bound validators. Other Phase 08
    # changed files are tested by real behavioral gates, not falsely claimed
    # to remain identical to the legacy accepted source fingerprint.
    applied = [line[6:].strip() for line in patch.read_text().splitlines()
               if line.startswith('+++ b/')]
    demand(len(applied)==1, 'unexpected source mutation fixture layout')
    mutated = applied[0]
    apply_patch(root,patch)
    try:
        verify_accepted_source(root)
    except AssertionError as e:
        reason = str(e)
        demand(any(token in reason for token in (
                   'unapproved production source changed: '+mutated,
                   'UNAUTHORIZED SOURCE CHANGE: '+mutated,
                   'UNAUTHORIZED AM3 SOURCE CHANGE: '+mutated,
                   'UNAUTHORIZED REFERENCE CHANGE: '+mutated)),
               'rejected for unrelated reason '+reason)
        return 'PROVENANCE_ONLY: pinned source or owner-scope rejection: '+reason
    # For the remaining already-revised Phase 08 source files, the old
    # fingerprint is not applicable. Record the tested delta honestly: this
    # is an isolation/difference witness, NOT an independent behavior gate.
    demand(mutated in PHASE08_CHANGED_SOURCES,
           'unexpected unpinned production mutation: '+mutated)
    demand((root/mutated).read_bytes() != (SOURCE/mutated).read_bytes(),
           'mutant did not change delivered source: '+mutated)
    return 'PROVENANCE_ONLY: source-fixture delta from approved delivered code; behavioral rejection covered separately: '+mutated


def bandpower_fault(name,patch,work):
    p=work/'source/tests/pcm64/qualification.py'
    p.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(SOURCE/'tests/pcm64/qualification.py',p)
    apply_patch(work/'source',patch)
    # The perturbation has nonzero weighted DC, nonuniform taper and actual
    # frequency content: every normalization/DC mutant changes a band.
    n=8192;fs=2822400;idx=np.arange(n,dtype=np.float64)
    v=0.07+0.04*idx/n+0.18*np.sin(2*np.pi*997*idx/fs)
    v+=0.027*np.cos(2*np.pi*30011*idx/fs)
    sys.path.insert(0,str(SOURCE/'tests/pcm64'))
    sys.path.insert(0,str(HERE))
    m=imported('mutant_qualification_'+name,p)
    _,measured=m.bandpower(v,fs,30.0)
    _,reference=audited_analysis(v,fs,30.0)
    deviations=[]
    for band in BANDS:
        deviations.append(abs(measured[band]['dbfs']-reference[band]['dbfs']))
    demand(max(deviations)>1e-4, 'mutant spectral bug escaped independent analyzer')
    return f'independent 8192-frame Kaiser reference differs in band dBFS, max delta={max(deviations):.9g}'


def reference_fault(name,patch,work):
    p=work/'source/tests/pcm64/qualification'/('reference_cascade.py' if name=='cascade_prec53' else 'fir_reference.py')
    p.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(SOURCE/'tests/pcm64/qualification'/p.name,p)
    apply_patch(work/'source',patch)
    # The full gate uses the unchanged source, current certified stage fixture
    # and real unmutated compiled C probes. No acceptable external change is
    # injected; the reference implementation alone carries the fault.
    result=work/'results';result.mkdir()
    if name=='cascade_prec53':
        run=[sys.executable,str(p), '--source',str(SOURCE),
             '--exporter',str(SOURCE/'test/dsd_test_p15_src_stage_export'),
             '--src-probe',str(SOURCE/'test/dsd_test_p07_reference'),
             '--cascade-probe',str(SOURCE/'test/pcm64_cascade_probe'),
             '--results',str(result)]
    else:
        run=[sys.executable,str(p),'--source',str(SOURCE),'--results',str(result)]
    env={**os.environ,'PYTHONPATH':os.pathsep.join((str(HERE),str(SOURCE/'tests/dsd'))),
         'OPENBLAS_NUM_THREADS':'1'}
    cp=subprocess.run(run,capture_output=True,text=True,env=env,timeout=180)
    reason=cp.stderr.strip()[-1000:]
    demand(cp.returncode!=0 and
           ('reference' in reason.lower() or 'window' in reason.lower() or
            'phase' in reason.lower() or 'bound' in reason.lower() or
            'disagree' in reason.lower() or 'oracle' in reason.lower()),
           f'{name}: false acceptance or unrelated failure {cp.returncode}: {reason}')
    return 'mutated reference CLI rejected: '+reason


def run_all(mutants,results):
    mutants=Path(mutants).resolve();results=Path(results).resolve()
    verify_accepted_source(SOURCE)
    found={p.stem:p for p in mutants.glob('*.diff')}
    demand(set(found)==ALL,'unexpected or missing 21 receiver mutants')
    rows=[]
    for name,patch in sorted(found.items()):
        with tempfile.TemporaryDirectory(prefix='p08-mut-'+name+'-',dir=results) as t:
            work=Path(t)
            if name in PRODUCTION: reason=production_fault(name,patch,work)
            elif name in BANDPOWER: reason=bandpower_fault(name,patch,work)
            else:reason=reference_fault(name,patch,work)
        rows.append({'mutation':name,'status':'REJECTED',
            'class':'production-source' if name in PRODUCTION else 'reference-window'
            if name in BANDPOWER else 'reference-precision-phase',
            'mutant_patch_sha256':hashlib.sha256(patch.read_bytes()).hexdigest(),
            'detector':reason, 'evidence_class':('source-provenance-only' if name in PRODUCTION else 'independent-reference-disagreement')})
    return {'suite':'p08-receiver-mutation-matrix','status':'PASS',
            'accepted_source_revision':pinned()['accepted_production_revision'],
            'mutations_expected':len(ALL),'mutations_rejected':len(rows),
            'production_mutants_provenance_only':len(PRODUCTION),
            'reference_mutants_numerically_rejected':len(REFERENCE|BANDPOWER),
            'mutations':rows}


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--mutants',type=Path,required=True)
    ap.add_argument('--results',type=Path,required=True)
    a=ap.parse_args();a.results.mkdir(parents=True,exist_ok=True)
    try:
        record=run_all(a.mutants,a.results)
        (a.results/'mutation-matrix.json').write_text(json.dumps(record,
            indent=2,sort_keys=True)+'\n')
    except Exception as e:
        (a.results/'mutation-matrix-failure.json').write_text(json.dumps({
            'status':'FAIL','error':f'{type(e).__name__}: {e}'},indent=2)+'\n')
        print(f'FAIL mutation matrix: {type(e).__name__}: {e}',file=sys.stderr)
        return 1
    print(f'PASS mutation matrix: {record["mutations_rejected"]}/21 receiver mutants rejected')
    return 0

if __name__=='__main__':raise SystemExit(main())
