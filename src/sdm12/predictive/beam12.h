#ifndef BEAM12_H
#define BEAM12_H
#include <stddef.h>
#include <stdint.h>
#define BEAM12_N 12
#define BEAM12_HMAX 64
#define BEAM12_WMAX 64
#define BEAM12_PMAX 16
#define BEAM12_MAGIC UINT64_C(0x4245414d31320101)
typedef struct {
 double d[12],c[12],k[12],a[12],proj[16][12],lambda,elimit;
 uint32_t h,w,stride,pn;
} BeamConfig;
typedef struct {
 double s[12],maxabs[12],s0min,s0max,emax,esum,qmax;
 uint64_t magic,samples,changed,plans,branches,maxrun,run;
 int64_t sum;
 uint32_t rolling,pop,status,failed_depth;
 int32_t old;
} BeamState;
enum { BEAM_OK=0,BEAM_ARGUMENT=1,BEAM_ENV=2,BEAM_INPUT=3,BEAM_STATE=4,BEAM_EXHAUSTION=5,BEAM_INVARIANT=6 };
int beam12_init(BeamState *s);
int beam12_validate(const BeamState *s);
int beam12_process(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done);
#endif
