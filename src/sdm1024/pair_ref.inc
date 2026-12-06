/* R2 independent scalar oracle: explicit pair sums and sparse recurrence.
 * Separate controller identity; not an R1 bit-exact optimization. */
#include "native.h"
#include <math.h>
#include <fenv.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif
int fp_ok(void){
 if(fegetround()!=FE_TONEAREST)return 0;
#if defined(__SSE2__)
 if(_mm_getcsr() & ((1u<<15)|(1u<<6)))return 0;
#elif defined(__aarch64__)
 uint64_t fpcr; __asm__("mrs %0, fpcr":"=r"(fpcr)); if(fpcr & ((1ull<<24)|(1ull<<19)))return 0;
#endif
 return 1;
}
size_t encode(const Config *c,State *s,const double *x,size_t n,size_t stride,uint8_t *out){
 if(s->status)return 0;
 if(c->order!=8||!fp_ok()){s->status=6;return 0;}
 for(size_t k=0;k<n;k++){
  if(!(k&7))out[k>>3]=0;
  double u=x[k*stride],v=u,d[8]={0};
  if(!(fabs(u)<=.5)){s->status=1;return k;}
  double p[4];
  for(unsigned j=0;j<4;j++)p[j]=c->a[2*j]*s->s[2*j]+c->a[2*j+1]*s->s[2*j+1];
  v=(u+(p[0]+p[1]))+(p[2]+p[3]);
  v=v+c->bias*s->prev;
  if(!isfinite(v)||fabs(v)>8){s->status=2;return k;}
  int bit=!signbit(v); double y=bit?1.:-1.;
  d[0]=s->s[0]-c->g[0]*s->s[1]+u-y;
  for(unsigned j=1;j<8;j+=2)d[j]=s->s[j]+s->s[j-1];
  for(unsigned j=2;j<8;j+=2)d[j]=s->s[j]+s->s[j-1]-c->g[j]*s->s[j+1];
  for(unsigned j=0;j<c->order;j++)if(!(fabs(d[j])<=caps[j])){s->status=3;s->coord=j;return k;}
  unsigned pop=s->pop+bit-(s->histn==28?((s->hist>>27)&1):0);
  if(s->histn>=27 && (pop<4||pop>24)){s->status=4;return k;}
  for(unsigned j=0;j<c->order;j++){s->s[j]=d[j];if(fabs(d[j])>s->peak[j])s->peak[j]=fabs(d[j]);}
  if(fabs(v)>s->vpeak)s->vpeak=fabs(v);
  s->pop=pop;s->hist=((s->hist<<1)|bit)&0xfffffff;
  if(s->histn<28)s->histn++;
  if(s->histn==28){if(pop<s->minpop)s->minpop=pop;if(pop>s->maxpop)s->maxpop=pop;}
  s->run=(s->prev==y)?s->run+1:1;if(s->run>s->maxrun)s->maxrun=s->run;
  s->prev=y;s->ones+=bit;s->frames++;
  out[k>>3]|=(uint8_t)(bit<<(7-(k&7)));
 }
 return n;
}
