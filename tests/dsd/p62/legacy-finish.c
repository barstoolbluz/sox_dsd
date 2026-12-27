/* P61 exact counterexample, plus a physical bounded EOF test. The huge
 * source is represented only by seeded counts: there is no huge audio run.
 * Actual filters, FIFO operations and zero-padding batches remain real. */
#include "sox_i.h"
#include "rate.c"
#include <inttypes.h>

int main(void)
{
  const uint64_t n=UINT64_C(10000000000000000);
  const uint64_t target=UINT64_C(18374234406899713);
  const uint64_t upper=UINT64_C(18374234406547775);
  const uint64_t before=UINT64_C(18374234406426647);
  lsx_rate_f64_config cfg={48002,88200,180.,95.,50};
  lsx_rate_f64_t *r=NULL;
  uint64_t emitted=0,old;
  double y[257];
  sox_dsd_status_t rc;
  int pass;
  sox_globals.log2_dft_min_size=10;
  if(lsx_rate_f64_create_legacy_effect(&cfg,&r)!=SOX_DSD_OK)return 2;
  /* Verify the original real stage descriptors. The P61 integer upper
   * bound allows every input, 65664 padded zeros, all preload and two
   * extra interpolation outputs. Recompute with a wide test integer. */
  if(r->rate.num_stages!=2 || r->rate.stages[0].fn!=dft_stage_fn ||
      r->rate.stages[0].L!=2 || r->rate.stages[0].step.parts.integer!=1 ||
      r->rate.stages[0].preload!=251 || r->rate.stages[1].preload!=12 ||
      r->rate.stages[1].step.all!=INT64_C(4674989119) ||
      r->padding_limit!=65536) return 2;
  {
    typedef __uint128_t wide;
    wide x=(wide)2*(n+65664+251)+12;
    uint64_t bound=(uint64_t)((x*((wide)1<<32)+4674989118)/4674989119)+2;
    uint64_t nominal=(uint64_t)(((wide)n*88200+48001)/48002);
    uint64_t actual=(uint64_t)(((wide)n*((wide)1<<33))/4674989119);
    if(bound!=upper || nominal!=target || actual!=before || target<=bound) return 2;
  }
  /* Seed the counters at EOF, with a pristine physical zero filter history.
   * This is a conservative EOF fixture, not a replay of the full phase
   * history of the huge job. No artificial FIFO occupancy or return codes. */
  r->accepted=n;
  r->rate.samples_in=(int64_t)n;
  r->delivered=before;
  old=r->padding_limit;
  do {
    size_t no=array_length(y);
    rc=lsx_rate_f64_finish(r,target,y,&no);
    for(size_t i=0;i<no;++i)if(y[i]!=0.)return 2;
    emitted+=no;
    if(rc==SOX_DSD_NEED_OUTPUT && !no)return 2;
  } while(rc==SOX_DSD_NEED_OUTPUT);
  pass=rc==SOX_DSD_DONE && r->delivered==target && emitted==target-before &&
       (uint64_t)(r->rate.samples_in-(int64_t)n)>old;
  printf("P61 counterexample: target=%"PRIu64" upper=%"PRIu64" seeded=%"PRIu64
      " emitted=%"PRIu64" status=%d padding=%"PRIu64" limit=%"PRIu64" %s\n",
      target,upper,before,emitted,(int)rc,(uint64_t)(r->rate.samples_in-(int64_t)n),
      r->padding_limit,pass?"PASS":"FAIL");
  if(rc!=SOX_DSD_DONE) {
    size_t no=1;
    if(lsx_rate_f64_finish(r,target,y,&no)!=rc || no)return 2;
  }
  lsx_rate_f64_destroy(r);
  return !pass;
}
