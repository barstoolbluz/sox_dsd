/* Independent channel SIMD, common-prefix transactional API.
 * Each lane is one independent physical 8-state modulator. No reassociation.
 * A rejection stops all lanes at the same sample, with rejecting lane(s)
 * marked using the original guard precedence; no lane commits that sample.
 * Input: n interleaved frames of LANES binary64 samples, one frozen config.
 * Output: LANES planar packed streams of at least ceil(n/8) bytes each,
 * separated by out_stride bytes; input/output/states must not overlap.
 * A sticky entry status stops the group without touching output or peers.
 * Callers must handle a rejected group explicitly; no fallback or reset. */
#include "native.h"
#include "byte_telemetry.h"
#ifndef SCALAR_TELEM
#error byte telemetry needs scalar counters
#endif
#ifndef LANES
#define LANES 2
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#else
#include <immintrin.h>
#include <fenv.h>
#endif
typedef double V __attribute__((vector_size(LANES*8)));
typedef uint64_t U __attribute__((vector_size(LANES*8)));
static inline V splat(double x){V v={0};for(unsigned j=0;j<LANES;j++)v[j]=x;return v;}
static inline U usplat(uint64_t x){U v={0};for(unsigned j=0;j<LANES;j++)v[j]=x;return v;}
static inline V selectv(U m,V a,V b){return (V)((m&(U)a)|(~m&(U)b));}
#ifndef SCALAR_TELEM
static inline U selectu(U m,U a,U b){return (m&a)|(~m&b);}
#endif
static inline V absv(V x){return (V)((U)x&usplat(UINT64_C(0x7fffffffffffffff)));}
static inline int all(U m){
#if defined(__aarch64__)
 return (m[0]&m[1])==UINT64_MAX;
#elif LANES==2
 return _mm_movemask_pd((__m128d)m)==3;
#elif LANES==4
 return _mm256_movemask_pd((__m256d)m)==15;
#elif LANES==8
 return _mm512_cmp_epi64_mask((__m512i)m,_mm512_set1_epi64(-1),_MM_CMPINT_EQ)==255;
#endif
}
static inline V maximum(V a,V b){return selectv((U)(b>a),b,a);}
#ifndef SCALAR_TELEM
static inline U umax(U a,U b){return selectu((U)(b>a),b,a);}
static inline U umin(U a,U b){return selectu((U)(b<a),b,a);}
#endif
int fp_ok(void){
#if defined(__aarch64__)
 uint64_t fpcr;__asm__ volatile("mrs %0, fpcr":"=r"(fpcr));return !(fpcr&((3ull<<22)|(1ull<<24)|(1ull<<19)|3ull));
#else
 return fegetround()==FE_TONEAREST&&!(_mm_getcsr()&((3u<<13)|(1u<<15)|(1u<<6)));
#endif
}
unsigned lane_count(void){return LANES;}
#ifdef FUSE_BIAS
static inline V exact_fma(V bias,V prev,V v){
#if defined(__aarch64__)
 return (V)vfmaq_f64((float64x2_t)v,(float64x2_t)bias,(float64x2_t)prev);
#elif LANES==2
 return (V)_mm_fmadd_pd((__m128d)bias,(__m128d)prev,(__m128d)v);
#elif LANES==4
 return (V)_mm256_fmadd_pd((__m256d)bias,(__m256d)prev,(__m256d)v);
#elif LANES==8
 return (V)_mm512_fmadd_pd((__m512d)bias,(__m512d)prev,(__m512d)v);
#endif
}
#endif
size_t encode_batch(const Config *c,State *state,const double *x,size_t n,uint8_t *out,size_t out_stride){
 for(unsigned j=0;j<LANES;j++)if(state[j].status)return 0;
 if(c->order!=8||!fp_ok()){for(unsigned j=0;j<LANES;j++)state[j].status=6;return 0;}
 V s[8],pk[8],a[8],cap[8];
 for(unsigned i=0;i<8;i++){
  a[i]=splat(c->a[i]);cap[i]=splat(caps[i]);
  for(unsigned j=0;j<LANES;j++){s[i][j]=state[j].s[i];pk[i][j]=state[j].peak[i];}
 }
 const V g0=splat(c->g[0]),g2=splat(c->g[2]),g4=splat(c->g[4]),g6=splat(c->g[6]),bias=splat(c->bias);
 const V zero=splat(0.),one=splat(1.),half=splat(.5),eight=splat(8.);
 const U uone=usplat(1);
#ifndef SCALAR_TELEM
 const U u28=usplat(28),u27=usplat(27),u24=usplat(24),u4=usplat(4),uzero=usplat(0),hm=usplat(0xfffffff);
#endif
 V prev,vpeak;
#ifdef SCALAR_TELEM
 uint32_t hist[LANES],hn[LANES],pop[LANES],minpop[LANES],maxpop[LANES];
 uint64_t ones[LANES],run[LANES],maxrun[LANES];unsigned last[LANES];
#else
 U hist,hn,pop,minpop,maxpop,ones,run,maxrun;
#endif
 for(unsigned j=0;j<LANES;j++){
  prev[j]=state[j].prev;vpeak[j]=state[j].vpeak;hist[j]=state[j].hist;hn[j]=state[j].histn;pop[j]=state[j].pop;minpop[j]=state[j].minpop;maxpop[j]=state[j].maxpop;ones[j]=state[j].ones;run[j]=state[j].run;maxrun[j]=state[j].maxrun;
#ifdef SCALAR_TELEM
  last[j]=state[j].prev==1.?1u:state[j].prev==-1.?0u:2u;
#endif
 }
#ifdef FUSE_BIAS
 int canonical=all((U)(prev==one)|(U)(prev==-one)|(U)(prev==zero));
#endif
 size_t k=0;
 for(;k<n;k++){
  V u;__builtin_memcpy(&u,x+k*LANES,sizeof(u));
  U ku=(U)(absv(u)<=half);
  V p0=a[0]*s[0]+a[1]*s[1],p1=a[2]*s[2]+a[3]*s[3],p2=a[4]*s[4]+a[5]*s[5],p3=a[6]*s[6]+a[7]*s[7];
  V v=(u+(p0+p1))+(p2+p3);
#ifdef FUSE_BIAS
  v=(canonical||k!=0)?exact_fma(bias,prev,v):v+bias*prev;
#else
  v=v+bias*prev;
#endif
  (void)zero;
  U kv=(U)(absv(v)<=eight);
  U sign=(U)v&usplat(UINT64_C(0x8000000000000000));
  U bit=uone-(sign>>63);V y=(V)(sign|(U)one);
  V d[8];d[0]=((s[0]-g0*s[1])+u)-y;d[1]=s[1]+s[0];d[2]=(s[2]+s[1])-g2*s[3];d[3]=s[3]+s[2];d[4]=(s[4]+s[3])-g4*s[5];d[5]=s[5]+s[4];d[6]=(s[6]+s[5])-g6*s[7];d[7]=s[7]+s[6];
  U kc[8];U good=ku&kv;
  V ad[8];for(unsigned i=0;i<8;i++){ad[i]=absv(d[i]);kc[i]=(U)(ad[i]<=cap[i]);good&=kc[i];}
  /* Population arithmetic has uint32_t semantics even for directed states. */
#ifdef SCALAR_TELEM
  uint32_t p[LANES];U kp;
  for(unsigned j=0;j<LANES;j++){p[j]=pop[j]+(unsigned)bit[j]-(hn[j]==28?((hist[j]>>27)&1u):0);kp[j]=(hn[j]<27||(p[j]>=4&&p[j]<=24))?UINT64_MAX:0;}
  good&=kp;
#else
  U p=(pop+bit-((hist>>27)&uone&(U)(hn==u28)))&usplat(UINT32_MAX);
  U kp=(U)(hn<u27)|((U)(p>=u4)&(U)(p<=u24));good&=kp;
#endif
  if(!all(good)){
   for(unsigned j=0;j<LANES;j++){
    if(!ku[j])state[j].status=1;
    else if(!kv[j])state[j].status=2;
    else{for(unsigned i=0;i<8;i++)if(!kc[i][j]){state[j].status=3;state[j].coord=i;break;}
      if(!state[j].status&&!kp[j])state[j].status=4;}
   }
   break;
  }
  for(unsigned i=0;i<8;i++){s[i]=d[i];pk[i]=maximum(pk[i],ad[i]);}
  vpeak=maximum(vpeak,absv(v));
#ifdef SCALAR_TELEM
  for(unsigned j=0;j<LANES;j++){
   unsigned b=(unsigned)bit[j];pop[j]=p[j];hist[j]=((hist[j]<<1)|b)&0xfffffff;if(hn[j]<28)hn[j]++;
   if(hn[j]==28){if(pop[j]<minpop[j])minpop[j]=pop[j];if(pop[j]>maxpop[j])maxpop[j]=pop[j];}
   /* Runs and ones are accounted for from committed bytes. */
  }
  prev=y;
#else
  pop=p;hist=((hist<<1)|bit)&hm;hn=hn+selectu((U)(hn<u28),uone,uzero);
  U full=(U)(hn==u28);minpop=selectu(full,umin(minpop,pop),minpop);maxpop=selectu(full,umax(maxpop,pop),maxpop);
  run=(run&(U)(prev==y))+uone;maxrun=umax(maxrun,run);prev=y;ones+=bit;
#endif
  if((k&7)==7)for(unsigned j=0;j<LANES;j++){unsigned b=hist[j]&255u;out[j*out_stride+(k>>3)]=(uint8_t)b;tele_byte(b,&last[j],&run[j],&maxrun[j],&ones[j]);}
 }
 if(k&7){for(unsigned j=0;j<LANES;j++){unsigned nbit=k&7;out[j*out_stride+(k>>3)]=(uint8_t)(hist[j]<<(8-nbit));tele_bits(hist[j],nbit,&last[j],&run[j],&maxrun[j],&ones[j]);}}
 else if(k<n){for(unsigned j=0;j<LANES;j++)out[j*out_stride+(k>>3)]=0;}
 for(unsigned j=0;j<LANES;j++){
  for(unsigned i=0;i<8;i++){state[j].s[i]=s[i][j];state[j].peak[i]=pk[i][j];}
  state[j].vpeak=vpeak[j];state[j].prev=prev[j];state[j].hist=(uint32_t)hist[j];state[j].histn=(uint32_t)hn[j];state[j].pop=(uint32_t)pop[j];state[j].minpop=(uint32_t)minpop[j];state[j].maxpop=(uint32_t)maxpop[j];state[j].ones=ones[j];state[j].run=run[j];state[j].maxrun=maxrun[j];state[j].frames+=k;
 }
 return k;
}
