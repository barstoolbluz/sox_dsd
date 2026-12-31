/* Rate dispatch for the certified switched-resonator modulators. */
#include "dsd_resonator.h"
#include <string.h>

#if DSD64_IQ_OK != DSD128_IQ_OK || DSD64_IQ_INPUT != DSD128_IQ_INPUT || \
    DSD64_IQ_PROOF_BREACH != DSD128_IQ_PROOF_BREACH
#  error resonator status codes must agree across rates
#endif

int lsx_dsd_resonator_supported(uint32_t native_hz)
{
  return native_hz==DSD64_IQ_RATE || native_hz==DSD128_IQ_RATE;
}

const char *lsx_dsd_resonator_identity(uint32_t native_hz)
{
  if (native_hz==DSD64_IQ_RATE) return dsd64_iq_identity();
  if (native_hz==DSD128_IQ_RATE) return dsd128_iq_identity();
  return NULL;
}

int lsx_dsd_resonator_init(lsx_dsd_resonator *r, uint32_t native_hz)
{
  if (!r) return LSX_DSD_RESONATOR_ARGUMENT;
  memset(r,0,sizeof(*r));
  r->native_hz=native_hz;
  {
    const lsx_sdm_lanes *lanes=lsx_sdm_lanes_select();
    if (lanes) {
      r->lanes=native_hz==DSD64_IQ_RATE?lanes->dsd64:lanes->dsd128;
      r->mono=native_hz==DSD64_IQ_RATE?lanes->dsd64_mono:lanes->dsd128_mono;
    }
  }
  if (native_hz==DSD64_IQ_RATE) return dsd64_iq_init(&r->u.dsd64);
  if (native_hz==DSD128_IQ_RATE) return dsd128_iq_init(&r->u.dsd128);
  return LSX_DSD_RESONATOR_ARGUMENT;
}

int lsx_dsd_resonator_process(lsx_dsd_resonator *r, const double *input,
    int8_t *output, size_t n)
{
  if (!r) return LSX_DSD_RESONATOR_ARGUMENT;
  if (r->native_hz==DSD64_IQ_RATE)
    return dsd64_iq_process(&r->u.dsd64,input,output,n);
  if (r->native_hz==DSD128_IQ_RATE)
    return dsd128_iq_process(&r->u.dsd128,input,output,n);
  return LSX_DSD_RESONATOR_ARGUMENT;
}

/* A valid stream in its ordinary mode; the energy query repeats the checks
 * of the frozen process() on the environment and the state. */
static double *ordinary(lsx_dsd_resonator *r, size_t n, uint64_t **samples)
{
  if (r->native_hz==DSD64_IQ_RATE) {
    dsd64_iq *c=&r->u.dsd64;
    const double e=dsd64_iq_energy(c);
    *samples=&c->samples;
    return e!=e || c->mode || n>UINT64_MAX-c->samples?NULL:c->state;
  } else {
    dsd128_iq *c=&r->u.dsd128;
    const double e=dsd128_iq_energy(c);
    *samples=&c->samples;
    return e!=e || c->mode || n>UINT64_MAX-c->samples?NULL:c->state;
  }
}

int lsx_dsd_resonator_block(lsx_dsd_resonator *l, lsx_dsd_resonator *r,
    const double *x, const double *y, size_t n, uint64_t *w)
{
  double z[16],*a,*b;
  uint64_t *na,*nb;
  unsigned j;
  if (!l->lanes || n>LSX_SDM_LANES_BLOCK) return 0;
  if (!r && l->mono) {
    if (!(a=ordinary(l,n,&na))) return 0;
    memcpy(z,a,8*sizeof(*z));
    if (!l->mono(z,NULL,x,n,w)) return 0;
    memcpy(a,z,8*sizeof(*z));
    *na+=n;
    return 1;
  }
  if (!r) {r=l;y=x;}
  if (r->native_hz!=l->native_hz || !(a=ordinary(l,n,&na)) || !(b=ordinary(r,n,&nb))) return 0;
  for (j=0;j<8;++j) {z[2*j]=a[j];z[2*j+1]=b[j];}
  if (!l->lanes(z,NULL,x,y,n,w)) return 0;
  for (j=0;j<8;++j) {a[j]=z[2*j];b[j]=z[2*j+1];}
  *na+=n;
  if (r!=l) *nb+=n;
  return 1;
}

void lsx_dsd_resonator_counters(const lsx_dsd_resonator *r,
    uint64_t *recovery_entries, uint64_t *recovery_steps)
{
  uint64_t entries=0,steps=0;
  if (r && r->native_hz==DSD64_IQ_RATE) {
    entries=r->u.dsd64.recovery_entries;steps=r->u.dsd64.recovery_steps;
  } else if (r && r->native_hz==DSD128_IQ_RATE) {
    entries=r->u.dsd128.recovery_entries;steps=r->u.dsd128.recovery_steps;
  }
  if (recovery_entries) *recovery_entries=entries;
  if (recovery_steps) *recovery_steps=steps;
}
