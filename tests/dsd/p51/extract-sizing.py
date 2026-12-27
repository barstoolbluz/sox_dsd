#!/usr/bin/env python3
"""Extract a disposable dry-sizing projection of the exact rate.c planner.
Only allocation/materialization is removed, not clock/filter parameter arithmetic.
Fail closed on anchors; never edit production source."""
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
def replace_once(a,b):
    global s
    assert s.count(a)==1, a
    s=s.replace(a,b)
a=s.index('    double * h = checked?lsx_design_lpf_checked')
b=s.index('  }\n  stage->fn = dft_stage_fn;',a)
s=s[:a]+'''    /* Dry design: Fn<0 executes the identical dimensional arithmetic,
     * returns before make_lpf. DFT length computed by exact helper. */
    lsx_design_lpf(Fp,Fs,-Fn,att,&num_taps,-k,-1.);
    f->post_peak=num_taps/2;
    dft_length=lsx_set_dft_length(num_taps);
    if (num_taps<=0 || dft_length<=0 || L>dft_length) return SOX_EINVAL;
    f->num_taps=num_taps;f->dft_length=dft_length;
'''+s[b:]
# Replace stage array allocation with reset static storage; no rate_close used.
a=s.index('  if (checked) {\n    p->stages=lsx_dsd_calloc')
b=s.index('  for (i = 0; i < p->num_stages; ++i)',a)
s=s[:a]+'''  static stage_t dry_stages[20];
  if (p->num_stages<1 || p->num_stages>=20) return SOX_EINVAL;
  memset(dry_stages,0,sizeof(dry_stages));p->stages=dry_stages;
'''+s[b:]
a=s.index('    if (!arb_stage.shared->poly_fir_coefs) {')
b=s.index('    arb_stage.fn = f1->fn;',a)
s=s[:a]+'''    dry_poly_bytes=(size_t)num_coefs4*phases*(order+1)*sizeof(sample_t);
    dry_poly_taps=num_coefs*phases-1;
    if (num_coefs<=0 || phases<=0 || dry_poly_taps<=0 || dry_poly_bytes!=(size_t)coefs_size)
      return SOX_EINVAL;
'''+s[b:]
# The FIFO setup following the planner descriptor construction is not needed.
a=s.index('  for (i = 0, s = p->stages; i < p->num_stages; ++i, ++s) {\n    lsx_fifo_create')
b=s.index('\n}',a)
s=s[:a]+'''  return SOX_SUCCESS; /* no backing FIFOs in dry sizing */
'''+s[b:]
# Place test witnesses before the unchanged planner.
replace_once('static int rate_init(', 'static size_t dry_poly_bytes;\nstatic int dry_poly_taps;\nstatic int rate_init(')
Path(sys.argv[2]).write_text(s)
