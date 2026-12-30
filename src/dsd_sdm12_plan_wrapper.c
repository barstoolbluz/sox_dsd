/* R16 allocates up to three SpecWorkers within a synchronous call.
 * Reserve the exact compiler-derived upper bound; release after all joins.
 * Resource refusal is explicit, never a silent worker-count downgrade. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>
extern int lsx_dsd_memory_claim(uint64_t);
extern void lsx_dsd_memory_release(uint64_t);
#define beam12_plan_process lsx_unmetered_beam12_plan_process
#include "sdm12/r16/beam12_plan.c"
#undef beam12_plan_process
int beam12_plan_process(const BeamConfig *p,BeamState *s,const double *in,
    size_t available,size_t commit,int8_t *out,size_t *done,unsigned workers)
{
  uint64_t charge;
  int rc, cancel;
  if (workers>3) return BEAM_ARGUMENT;
  charge=commit>=SPEC_MIN_COMMIT?sizeof(SpecWorker)*workers:0;
  if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,&cancel)) return BEAM_ENV;
  if (charge && !lsx_dsd_memory_claim(charge)) {
    if(done)*done=0;
    pthread_setcancelstate(cancel,NULL);
    return BEAM_STATE;
  }
  rc=lsx_unmetered_beam12_plan_process(p,s,in,available,commit,out,done,workers);
  if (charge) lsx_dsd_memory_release(charge);
  pthread_setcancelstate(cancel,NULL);
  return rc;
}
