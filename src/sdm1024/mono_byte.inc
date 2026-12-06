/* Strict ordered binary64 kernel. Compile a separate DSO for each ISA/policy.
 * FUSE_BIAS is exact for reachable prev in {-1, +/-0, +1} and finite bias;
 * Fused-core arithmetic is not part of this controller.
 * All decisions, state checks and population checks precede commit. */
#ifdef FUSE_CORE
#error Fused-core arithmetic is excluded from production SDM1024
#endif
#include "native.h"
#if defined(NEON)
#include <arm_neon.h>
#else
#include <immintrin.h>
#include <fenv.h>
#endif
#include "byte_telemetry.h"
static inline double ab(double x){return __builtin_fabs(x);}
static inline unsigned positive(double x){union {double d;uint64_t u;} a={.d=x};return (unsigned)(1-(a.u>>63));}
int fp_ok(void){
#if defined(NEON)
 uint64_t fpcr; __asm__ volatile("mrs %0, fpcr":"=r"(fpcr));
 return !(fpcr & ((3ull<<22)|(1ull<<24)|(1ull<<19)|3ull));
#else
 return fegetround()==FE_TONEAREST&&!(_mm_getcsr()&((3u<<13)|(1u<<15)|(1u<<6)));
#endif
}
#if defined(NEON)
#define V float64x2_t
static inline V peakmax(V p,V v){return vbslq_f64(vcgtq_f64(v,p),v,p);}
static inline V ld(const double*p,int i){return vld1q_f64(p+i);}
static inline double lane0(V v){return vgetq_lane_f64(v,0);}
#elif defined(ZMM)
#define V __m512d
static inline double lane0(V v){return _mm_cvtsd_f64(_mm512_castpd512_pd128(v));}
#else
#define V __m256d
static inline V even(const double *a){return _mm256_setr_pd(a[0],a[2],a[4],a[6]);}
static inline V odd(const double *a){return _mm256_setr_pd(a[1],a[3],a[5],a[7]);}
static inline void scatter(double*a,V e,V o){double x[4],y[4];_mm256_storeu_pd(x,e);_mm256_storeu_pd(y,o);for(int j=0;j<4;j++){a[2*j]=x[j];a[2*j+1]=y[j];}}
static inline double lane0(V v){return _mm_cvtsd_f64(_mm256_castpd256_pd128(v));}
#endif

size_t encode(const Config*c,State*s,const double*x,size_t n,size_t stride,uint8_t*out){
 if(s->status)return 0;
 if(c->order!=8||!fp_ok()){s->status=6;return 0;}
 const double bias=c->bias;
#if defined(SPLIT) && !defined(NEON) && !defined(ZMM)
 const double g0=c->g[0];
#endif
#ifdef FUSE_BIAS
 const int canonical= s->prev==1. || s->prev==-1. || s->prev==0.;
#endif
#if defined(NEON)
#ifdef NEON_BANK
 V e0=vuzp1q_f64(ld(s->s,0),ld(s->s,2)),e1=vuzp1q_f64(ld(s->s,4),ld(s->s,6));
 V o0=vuzp2q_f64(ld(s->s,0),ld(s->s,2)),o1=vuzp2q_f64(ld(s->s,4),ld(s->s,6));
 V pe0=vuzp1q_f64(ld(s->peak,0),ld(s->peak,2)),pe1=vuzp1q_f64(ld(s->peak,4),ld(s->peak,6));
 V po0=vuzp2q_f64(ld(s->peak,0),ld(s->peak,2)),po1=vuzp2q_f64(ld(s->peak,4),ld(s->peak,6));
 const V ae0=vuzp1q_f64(ld(c->a,0),ld(c->a,2)),ae1=vuzp1q_f64(ld(c->a,4),ld(c->a,6));
 const V ao0=vuzp2q_f64(ld(c->a,0),ld(c->a,2)),ao1=vuzp2q_f64(ld(c->a,4),ld(c->a,6));
 const V gg0=vuzp1q_f64(ld(c->g,0),ld(c->g,2)),gg1=vuzp1q_f64(ld(c->g,4),ld(c->g,6));
 const V ce0=vuzp1q_f64(ld(caps,0),ld(caps,2)),ce1=vuzp1q_f64(ld(caps,4),ld(caps,6));
 const V co0=vuzp2q_f64(ld(caps,0),ld(caps,2)),co1=vuzp2q_f64(ld(caps,4),ld(caps,6));
 const double g0=c->g[0];
#else
 V z0=ld(s->s,0),z1=ld(s->s,2),z2=ld(s->s,4),z3=ld(s->s,6);
 V pk0=ld(s->peak,0),pk1=ld(s->peak,2),pk2=ld(s->peak,4),pk3=ld(s->peak,6);
 const V a0=ld(c->a,0),a1=ld(c->a,2),a2=ld(c->a,4),a3=ld(c->a,6);
 const V cap0=ld(caps,0),cap1=ld(caps,2),cap2=ld(caps,4),cap3=ld(caps,6);
 const double g0=c->g[0],g1=c->g[2],g2=c->g[4],g3=c->g[6];
#endif
#elif defined(ZMM)
#ifdef ZBANK
 const __m512i bank=_mm512_setr_epi64(0,2,4,6,1,3,5,7),unbank=_mm512_setr_epi64(0,4,1,5,2,6,3,7);
 V z=_mm512_permutexvar_pd(bank,_mm512_loadu_pd(s->s)),pk=_mm512_permutexvar_pd(bank,_mm512_loadu_pd(s->peak));
 const V a=_mm512_permutexvar_pd(bank,_mm512_loadu_pd(c->a)),g=_mm512_permutexvar_pd(bank,_mm512_loadu_pd(c->g)),cap=_mm512_permutexvar_pd(bank,_mm512_loadu_pd(caps));
 const __m512i back=_mm512_setr_epi64(4,4,5,6,0,1,2,3),next=_mm512_setr_epi64(4,5,6,7,4,5,6,7);
#else
 V z=_mm512_loadu_pd(s->s),pk=_mm512_loadu_pd(s->peak);
 const V a=_mm512_loadu_pd(c->a),g=_mm512_loadu_pd(c->g),cap=_mm512_loadu_pd(caps);
 const __m512i back=_mm512_setr_epi64(0,0,1,2,3,4,5,6),next=_mm512_setr_epi64(1,1,3,3,5,5,7,7);
#endif
 const __m512i abs_mask=_mm512_set1_epi64(INT64_MAX);
#else
 V e=even(s->s),o=odd(s->s),pe=even(s->peak),po=odd(s->peak);
 const V ae=even(c->a),ao=odd(c->a),g=even(c->g),ce=even(caps),co=odd(caps),sign=_mm256_set1_pd(-0.0);
#endif
 double prev=s->prev,vpeak=s->vpeak;uint64_t ones=s->ones,run=s->run,maxrun=s->maxrun;
 uint32_t hist=s->hist,hn=s->histn,pop=s->pop,minpop=s->minpop,maxpop=s->maxpop;
#ifdef HISTMASK
 uint32_t outgoing=hn==28?1u<<27:0;
#endif
#ifdef RUNBIT
 unsigned lastbit=prev==1.?1u:prev==-1.?0u:2u;
#endif
#if defined(PREBIAS) || defined(BIASSELECT)
 double bp=bias*prev;
#endif
 size_t k=0;
 for(;k<n;k++){
  double u=x[k*stride];if(!(ab(u)<=.5)){s->status=1;break;}
#if defined(SPLIT) && !defined(NEON) && !defined(ZMM)
  /* Nondecision-dependent recurrence work can overlap the reduction. */
  double dbase=lane0(e)-g0*lane0(o)+u;
#if defined(AVX1)
  V prior=_mm256_shuffle_pd(_mm256_permute2f128_pd(o,o,0x01),o,0x5);
#else
  V prior=_mm256_permute4x64_pd(o,_MM_SHUFFLE(2,1,0,0));
#endif
  V oddnext=_mm256_add_pd(o,e);
  V evennext=_mm256_sub_pd(_mm256_add_pd(e,prior),_mm256_mul_pd(g,o));
#endif
#if defined(NEON)
#ifdef NEON_BANK
  double l=vaddvq_f64(vaddq_f64(vmulq_f64(ae0,e0),vmulq_f64(ao0,o0)));
  double h=vaddvq_f64(vaddq_f64(vmulq_f64(ae1,e1),vmulq_f64(ao1,o1)));
#else
  V m0=vmulq_f64(a0,z0),m1=vmulq_f64(a1,z1),m2=vmulq_f64(a2,z2),m3=vmulq_f64(a3,z3);
  double l=vaddvq_f64(vpaddq_f64(m0,m1)),h=vaddvq_f64(vpaddq_f64(m2,m3));
#endif
#elif defined(ZMM)
  V m=_mm512_mul_pd(a,z);
#ifdef ZBANK
  __m256d products=_mm256_add_pd(_mm512_castpd512_pd256(m),_mm512_extractf64x4_pd(m,1));
  __m128d low=_mm256_castpd256_pd128(products),high=_mm256_extractf128_pd(products,1);
  double l=_mm_cvtsd_f64(_mm_add_sd(low,_mm_unpackhi_pd(low,low)));
  double h=_mm_cvtsd_f64(_mm_add_sd(high,_mm_unpackhi_pd(high,high)));
#else
  __m256d q=_mm256_hadd_pd(_mm512_castpd512_pd256(m),_mm512_extractf64x4_pd(m,1));
  __m128d r=_mm_add_pd(_mm256_castpd256_pd128(q),_mm256_extractf128_pd(q,1));
  double l=_mm_cvtsd_f64(r),h=_mm_cvtsd_f64(_mm_unpackhi_pd(r,r));
#endif
#else
  V products=_mm256_add_pd(_mm256_mul_pd(ae,e),_mm256_mul_pd(ao,o));
  __m128d low=_mm256_castpd256_pd128(products),high=_mm256_extractf128_pd(products,1);
#ifdef OLDREDUCE
  double l=_mm_cvtsd_f64(_mm_add_sd(low,_mm_unpackhi_pd(low,low)));
  double h=_mm_cvtsd_f64(_mm_add_sd(high,_mm_unpackhi_pd(high,high)));
#else
  __m128d sum=_mm_add_pd(_mm_unpacklo_pd(low,high),_mm_unpackhi_pd(low,high));
  double l=_mm_cvtsd_f64(sum),h=_mm_cvtsd_f64(_mm_unpackhi_pd(sum,sum));
#endif
#endif
#if defined(PREBIAS) || defined(BIASSELECT)
  double v=((u+l)+h)+bp;
#elif defined(FUSE_BIAS)
  double v=(u+l)+h;
  /* Only the first call sample may have an externally supplied prev. */
  v=(canonical || k!=0)?__builtin_fma(bias,prev,v):v+bias*prev;
#else
  double v=((u+l)+h)+bias*prev;
#endif
  if(!(ab(v)<=8)){s->status=2;break;}
  unsigned bit=positive(v);
#if defined(VECTORY) && !defined(NEON)
  double y=_mm_cvtsd_f64(_mm_or_pd(_mm_and_pd(_mm_set_sd(v),_mm_set_sd(-0.0)),_mm_set_sd(1.0)));
#elif defined(FASTY)
  union {double d;uint64_t u;} vy={.d=v},sy={.u=UINT64_C(0x3ff0000000000000)|(vy.u&UINT64_C(0x8000000000000000))};double y=sy.d;
#else
  double y=bit?1.:-1.;
#endif
#if defined(NEON)
#ifdef NEON_BANK
  V no0=vaddq_f64(o0,e0),no1=vaddq_f64(o1,e1);
  V ne0=vsubq_f64(vaddq_f64(e0,vextq_f64(o0,o0,1)),vmulq_f64(gg0,o0));
  V ne1=vsubq_f64(vaddq_f64(e1,vextq_f64(o0,o1,1)),vmulq_f64(gg1,o1));
  ne0=vsetq_lane_f64((lane0(e0)-g0*lane0(o0)+u)-y,ne0,0);
  V be0=vabsq_f64(ne0),be1=vabsq_f64(ne1),bo0=vabsq_f64(no0),bo1=vabsq_f64(no1);
  uint64x2_t ke0=vcleq_f64(be0,ce0),ke1=vcleq_f64(be1,ce1),ko0=vcleq_f64(bo0,co0),ko1=vcleq_f64(bo1,co1);
  uint64x2_t ok=vandq_u64(vandq_u64(ke0,ke1),vandq_u64(ko0,ko1));
  if((vgetq_lane_u64(ok,0)&vgetq_lane_u64(ok,1))!=UINT64_MAX){uint64_t bits[8];vst1q_u64(bits,vzip1q_u64(ke0,ko0));vst1q_u64(bits+2,vzip2q_u64(ke0,ko0));vst1q_u64(bits+4,vzip1q_u64(ke1,ko1));vst1q_u64(bits+6,vzip2q_u64(ke1,ko1));s->status=3;for(unsigned j=0;j<8;j++)if(!bits[j]){s->coord=j;break;}break;}
#else
  /* Two physical coordinates per register, no horizontal reassociation. */
  V n0=vaddq_f64(z0,vdupq_laneq_f64(z0,0));
  double d0=(lane0(z0)-g0*vgetq_lane_f64(z0,1)+u)-y;
  n0=vsetq_lane_f64(d0,n0,0);
  V n1=vaddq_f64(z1,vextq_f64(z0,z1,1)),n2=vaddq_f64(z2,vextq_f64(z1,z2,1)),n3=vaddq_f64(z3,vextq_f64(z2,z3,1));
  n1=vsetq_lane_f64(lane0(n1)-g1*vgetq_lane_f64(z1,1),n1,0);
  n2=vsetq_lane_f64(lane0(n2)-g2*vgetq_lane_f64(z2,1),n2,0);
  n3=vsetq_lane_f64(lane0(n3)-g3*vgetq_lane_f64(z3,1),n3,0);
  V b0=vabsq_f64(n0),b1=vabsq_f64(n1),b2=vabsq_f64(n2),b3=vabsq_f64(n3);
  uint64x2_t k0=vcleq_f64(b0,cap0),k1=vcleq_f64(b1,cap1),k2=vcleq_f64(b2,cap2),k3=vcleq_f64(b3,cap3);
  uint64x2_t ok=vandq_u64(vandq_u64(k0,k1),vandq_u64(k2,k3));
  if((vgetq_lane_u64(ok,0)&vgetq_lane_u64(ok,1))!=UINT64_MAX){uint64_t bits[8];vst1q_u64(bits,k0);vst1q_u64(bits+2,k1);vst1q_u64(bits+4,k2);vst1q_u64(bits+6,k3);s->status=3;for(unsigned j=0;j<8;j++)if(!bits[j]){s->coord=j;break;}break;}
#endif
#elif defined(ZMM)
  V base=_mm512_mask_add_pd(z,0xfe,z,_mm512_permutexvar_pd(back,z));
#ifdef ZBANK
  V nz=_mm512_mask_sub_pd(base,0x0f,base,_mm512_mul_pd(g,_mm512_permutexvar_pd(next,z)));
#else
  V nz=_mm512_mask_sub_pd(base,0x55,base,_mm512_mul_pd(g,_mm512_permutexvar_pd(next,z)));
#endif
  double d0=(lane0(nz)+u)-y;
#ifdef ZSPLIT
#ifdef ZBANK
  d0=(lane0(z)-c->g[0]*_mm_cvtsd_f64(_mm256_castpd256_pd128(_mm512_extractf64x4_pd(z,1)))+u)-y;
#else
  d0=(lane0(z)-c->g[0]*_mm_cvtsd_f64(_mm_unpackhi_pd(_mm512_castpd512_pd128(z),_mm512_castpd512_pd128(z)))+u)-y;
#endif
#endif
  nz=_mm512_mask_mov_pd(nz,1,_mm512_set1_pd(d0));
  V az=_mm512_castsi512_pd(_mm512_and_si512(_mm512_castpd_si512(nz),abs_mask));
  unsigned good=_mm512_cmp_pd_mask(az,cap,_CMP_LE_OQ);
  if(good!=255){s->status=3;
#ifdef ZBANK
   for(unsigned j=0;j<4;j++){if(!(good&(1u<<j))){s->coord=2*j;break;}if(!(good&(1u<<(j+4)))){s->coord=2*j+1;break;}}
#else
   s->coord=__builtin_ctz((~good)&255u);
#endif
   break;}
#else
#ifdef SPLIT
  double d0=dbase-y;
#else
#if defined(AVX1)
  V prior=_mm256_shuffle_pd(_mm256_permute2f128_pd(o,o,0x01),o,0x5);
#else
  V prior=_mm256_permute4x64_pd(o,_MM_SHUFFLE(2,1,0,0));
#endif
  V oddnext=_mm256_add_pd(o,e);
  V base=_mm256_blend_pd(_mm256_add_pd(e,prior),e,1);
  V evennext=_mm256_sub_pd(base,_mm256_mul_pd(g,o));
  double d0=(lane0(evennext)+u)-y;
#endif
  evennext=_mm256_blend_pd(evennext,_mm256_set1_pd(d0),1);
  V abse=_mm256_andnot_pd(sign,evennext),abso=_mm256_andnot_pd(sign,oddnext);
#ifdef JOINTGUARD
  V ke=_mm256_cmp_pd(abse,ce,_CMP_LE_OQ),ko=_mm256_cmp_pd(abso,co,_CMP_LE_OQ);
  if(_mm256_movemask_pd(_mm256_and_pd(ke,ko))!=15){
   unsigned be=(unsigned)_mm256_movemask_pd(ke),bo=(unsigned)_mm256_movemask_pd(ko);
   s->status=3;for(unsigned j=0;j<4;j++){if(!(be&(1u<<j))){s->coord=2*j;break;}if(!(bo&(1u<<j))){s->coord=2*j+1;break;}}break;}
#else
#ifdef MASKGUARD
  unsigned be=_mm256_cmp_pd_mask(abse,ce,_CMP_LE_OQ),bo=_mm256_cmp_pd_mask(abso,co,_CMP_LE_OQ);
#else
  unsigned be=(unsigned)_mm256_movemask_pd(_mm256_cmp_pd(abse,ce,_CMP_LE_OQ)),bo=(unsigned)_mm256_movemask_pd(_mm256_cmp_pd(abso,co,_CMP_LE_OQ));
#endif
  if((be&bo)!=15){s->status=3;for(unsigned j=0;j<4;j++){if(!(be&(1u<<j))){s->coord=2*j;break;}if(!(bo&(1u<<j))){s->coord=2*j+1;break;}}break;}
#endif
#endif
#ifdef HISTMASK
  unsigned p=pop+bit-((hist&outgoing)>>27);
#else
  unsigned p=pop+bit-(hn==28?((hist>>27)&1):0);
#endif
  if(hn>=27&&(p<4||p>24)){s->status=4;break;}
#if defined(NEON)
#ifdef NEON_BANK
  e0=ne0;e1=ne1;o0=no0;o1=no1;pe0=peakmax(pe0,be0);pe1=peakmax(pe1,be1);po0=peakmax(po0,bo0);po1=peakmax(po1,bo1);
#else
  z0=n0;z1=n1;z2=n2;z3=n3;pk0=peakmax(pk0,b0);pk1=peakmax(pk1,b1);pk2=peakmax(pk2,b2);pk3=peakmax(pk3,b3);
#endif
#elif defined(ZMM)
  z=nz;pk=_mm512_max_pd(az,pk);
#else
  e=evennext;o=oddnext;pe=_mm256_max_pd(abse,pe);po=_mm256_max_pd(abso,po);
#endif
  if(ab(v)>vpeak)vpeak=ab(v);
  pop=p;hist=((hist<<1)|bit)&0xfffffff;if(hn<28)hn++;
  if(hn==28){if(pop<minpop)minpop=pop;if(pop>maxpop)maxpop=pop;
#ifdef HISTMASK
   outgoing=1u<<27;
#endif
  }
  prev=y;
#if defined(BIASSELECT)
  bp=bit?bias:-bias;
#elif defined(PREBIAS)
  bp=bias*y;
#endif
  /* The rolling population register already contains the output byte. */
  if((k&7)==7){unsigned b=hist&255u;out[k>>3]=(uint8_t)b;tele_byte(b,&lastbit,&run,&maxrun,&ones);}
 }
 if(k&7){unsigned nbit=k&7;out[k>>3]=(uint8_t)(hist<<(8-nbit));tele_bits(hist,nbit,&lastbit,&run,&maxrun,&ones);}else if(k<n)out[k>>3]=0;
#if defined(NEON)
#ifdef NEON_BANK
 vst1q_f64(s->s,vzip1q_f64(e0,o0));vst1q_f64(s->s+2,vzip2q_f64(e0,o0));vst1q_f64(s->s+4,vzip1q_f64(e1,o1));vst1q_f64(s->s+6,vzip2q_f64(e1,o1));
 vst1q_f64(s->peak,vzip1q_f64(pe0,po0));vst1q_f64(s->peak+2,vzip2q_f64(pe0,po0));vst1q_f64(s->peak+4,vzip1q_f64(pe1,po1));vst1q_f64(s->peak+6,vzip2q_f64(pe1,po1));
#else
 vst1q_f64(s->s,z0);vst1q_f64(s->s+2,z1);vst1q_f64(s->s+4,z2);vst1q_f64(s->s+6,z3);vst1q_f64(s->peak,pk0);vst1q_f64(s->peak+2,pk1);vst1q_f64(s->peak+4,pk2);vst1q_f64(s->peak+6,pk3);
#endif
#elif defined(ZMM)
#ifdef ZBANK
 _mm512_storeu_pd(s->s,_mm512_permutexvar_pd(unbank,z));_mm512_storeu_pd(s->peak,_mm512_permutexvar_pd(unbank,pk));
#else
 _mm512_storeu_pd(s->s,z);_mm512_storeu_pd(s->peak,pk);
#endif
#else
 scatter(s->s,e,o);scatter(s->peak,pe,po);
#endif
 s->vpeak=vpeak;s->prev=prev;s->ones=ones;s->run=run;s->maxrun=maxrun;s->hist=hist;s->histn=hn;s->pop=pop;s->minpop=minpop;s->maxpop=maxpop;s->frames+=k;
 return k;
}
