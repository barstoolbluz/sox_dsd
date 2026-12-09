/* Two-channel exact common-prefix encoder. Two channels share the config,
 * not physical state, history or telemetry. See batch.c for the API contract.
 * State layout: [L_even0,R_even0,L_even2,R_even2,...], odd bank likewise.
 * No fallback. All original admissions precede group commit. */
#include "native.h"
#include <immintrin.h>
#include <fenv.h>
#include <math.h>
#include "byte_telemetry.h"
#ifdef VTELEM
#error byte telemetry uses scalar counters
#endif
int fp_ok(void){return fegetround()==FE_TONEAREST&&!(_mm_getcsr()&((3u<<13)|(1u<<15)|(1u<<6)));}
unsigned lane_count(void){return 2;}
#ifdef VTELEM
typedef uint64_t U __attribute__((vector_size(16)));
static inline U us(uint64_t x){return (U){x,x};}
static inline U sel(U m,U a,U b){return (m&a)|(~m&b);}
static inline U umax(U a,U b){return sel((U)(b>a),b,a);}
static inline U umin(U a,U b){return sel((U)(b<a),b,a);}
#endif
static inline __m128d abs2(__m128d v){return _mm_andnot_pd(_mm_set1_pd(-0.),v);}
static inline __m128d max2(__m128d p,__m128d v){return _mm_max_pd(v,p);}
#ifndef WIDE
static inline __m256d abs4(__m256d v){return _mm256_andnot_pd(_mm256_set1_pd(-0.),v);}
static inline __m256d max4(__m256d p,__m256d v){return _mm256_max_pd(v,p);}
#endif
static inline __m128d lo(__m256d v){return _mm256_castpd256_pd128(v);}
static inline __m128d hi(__m256d v){return _mm256_extractf128_pd(v,1);}
static inline __m256d coeff4(const double *p,unsigned i){return _mm256_setr_pd(p[i],p[i],p[i+2],p[i+2]);}
static inline __m256d load4(State *s,int peak,unsigned i){const double *a=peak?s[0].peak:s[0].s,*b=peak?s[1].peak:s[1].s;return _mm256_setr_pd(a[i],b[i],a[i+2],b[i+2]);}
static inline void save4(State *s,int peak,unsigned i,__m256d v){double a[4];_mm256_storeu_pd(a,v);double *l=peak?s[0].peak:s[0].s,*r=peak?s[1].peak:s[1].s;l[i]=a[0];r[i]=a[1];l[i+2]=a[2];r[i+2]=a[3];}
#if defined(WIDE)
static inline __m512d join8(__m256d a,__m256d b){return _mm512_insertf64x4(_mm512_castpd256_pd512(a),b,1);}
static inline __m256d lo8(__m512d a){return _mm512_castpd512_pd256(a);}
static inline __m256d hi8(__m512d a){return _mm512_extractf64x4_pd(a,1);}
static inline __m512d abs8(__m512d v){return _mm512_castsi512_pd(_mm512_and_si512(_mm512_castpd_si512(v),_mm512_set1_epi64(INT64_MAX)));}
static inline __m512d max8(__m512d p,__m512d v){return _mm512_max_pd(v,p);}
#endif
size_t encode_batch(const Config *c,State *s,const double *x,size_t n,uint8_t *out,size_t out_stride){
 if(s[0].status||s[1].status)return 0;
 if(c->order!=8||!fp_ok()){s[0].status=s[1].status=6;return 0;}
 __m128d prev=_mm_setr_pd(s[0].prev,s[1].prev),vpeak=_mm_setr_pd(s[0].vpeak,s[1].vpeak);
 const __m128d one=_mm_set1_pd(1.),sign=_mm_set1_pd(-0.),bias=_mm_set1_pd(c->bias),half=_mm_set1_pd(.5),eight=_mm_set1_pd(8.),zero=_mm_setzero_pd();
#ifdef FUSE_BIAS
 const int canonical=_mm_movemask_pd(_mm_or_pd(_mm_or_pd(_mm_cmpeq_pd(prev,one),_mm_cmpeq_pd(prev,_mm_set1_pd(-1.))),_mm_cmpeq_pd(prev,zero)))==3;
#endif
 (void)zero;
#ifdef WIDE
 __m512d e=join8(load4(s,0,0),load4(s,0,4)),o=join8(load4(s,0,1),load4(s,0,5)),pe=join8(load4(s,1,0),load4(s,1,4)),po=join8(load4(s,1,1),load4(s,1,5));
 const __m512d ae=join8(coeff4(c->a,0),coeff4(c->a,4)),ao=join8(coeff4(c->a,1),coeff4(c->a,5)),g=join8(coeff4(c->g,0),coeff4(c->g,4)),ce=join8(coeff4(caps,0),coeff4(caps,4)),co=join8(coeff4(caps,1),coeff4(caps,5));
 const __m512i prior=_mm512_setr_epi64(0,1,0,1,2,3,4,5);
#else
 __m256d e0=load4(s,0,0),o0=load4(s,0,1),e1=load4(s,0,4),o1=load4(s,0,5),pe0=load4(s,1,0),po0=load4(s,1,1),pe1=load4(s,1,4),po1=load4(s,1,5);
 const __m256d ae0=coeff4(c->a,0),ao0=coeff4(c->a,1),ae1=coeff4(c->a,4),ao1=coeff4(c->a,5),g0=coeff4(c->g,0),g1=coeff4(c->g,4),ce0=coeff4(caps,0),co0=coeff4(caps,1),ce1=coeff4(caps,4),co1=coeff4(caps,5);
#endif
#ifdef R7_PAIR_POP32
 /* Low two uint32 lanes hold independent population windows; upper lanes
  * are ignored. All unsigned arithmetic wraps exactly like the scalar path. */
 __m128i hv=_mm_setr_epi32(s[0].hist,s[1].hist,0,0),
   nv=_mm_setr_epi32(s[0].histn,s[1].histn,0,0),
   pv=_mm_setr_epi32(s[0].pop,s[1].pop,0,0),
   mnv=_mm_setr_epi32(s[0].minpop,s[1].minpop,0,0),
   mxv=_mm_setr_epi32(s[0].maxpop,s[1].maxpop,0,0);
 const __m128i i1=_mm_set1_epi32(1), i27=_mm_set1_epi32(27),
   i28=_mm_set1_epi32(28), i4=_mm_set1_epi32(4), i20=_mm_set1_epi32(20),
   hmask=_mm_set1_epi32(0xfffffff);
 uint32_t hist[2],hn[2],pop[2],minpop[2],maxpop[2];uint64_t run[2],maxrun[2],ones[2];unsigned last[2];
#elif defined(VTELEM)
 U hist,hn,pop,minpop,maxpop,run,maxrun,ones,last;
#else
 uint32_t hist[2],hn[2],pop[2],minpop[2],maxpop[2];uint64_t run[2],maxrun[2],ones[2];unsigned last[2];
#endif
 for(unsigned j=0;j<2;j++){hist[j]=s[j].hist;hn[j]=s[j].histn;pop[j]=s[j].pop;minpop[j]=s[j].minpop;maxpop[j]=s[j].maxpop;run[j]=s[j].run;maxrun[j]=s[j].maxrun;ones[j]=s[j].ones;last[j]=s[j].prev==1.?1u:s[j].prev==-1.?0u:2u;}
 size_t k=0;
 for(;k<n;k++){
  __m128d u=_mm_loadu_pd(x+2*k);
  unsigned ku=(unsigned)_mm_movemask_pd(_mm_cmple_pd(abs2(u),half));
#ifdef WIDE
  __m512d p=_mm512_add_pd(_mm512_mul_pd(ae,e),_mm512_mul_pd(ao,o));
  __m128d l=_mm_add_pd(lo(lo8(p)),hi(lo8(p))),h=_mm_add_pd(lo(hi8(p)),hi(hi8(p)));
  __m512d no=_mm512_add_pd(o,e);
  __m512d ne=_mm512_sub_pd(_mm512_mask_add_pd(e,0xfc,e,_mm512_permutexvar_pd(prior,o)),_mm512_mul_pd(g,o));
  __m128d db=_mm_add_pd(lo(lo8(ne)),u);
#else
  __m256d p0=_mm256_add_pd(_mm256_mul_pd(ae0,e0),_mm256_mul_pd(ao0,o0)),p1=_mm256_add_pd(_mm256_mul_pd(ae1,e1),_mm256_mul_pd(ao1,o1));
  __m128d l=_mm_add_pd(lo(p0),hi(p0)),h=_mm_add_pd(lo(p1),hi(p1));
  __m256d no0=_mm256_add_pd(o0,e0),no1=_mm256_add_pd(o1,e1);
  __m256d prior0=_mm256_permute2f128_pd(o0,o0,0x00),prior1=_mm256_permute2f128_pd(o0,o1,0x21);
  __m256d ne0=_mm256_sub_pd(_mm256_blend_pd(_mm256_add_pd(e0,prior0),e0,3),_mm256_mul_pd(g0,o0));
  __m256d ne1=_mm256_sub_pd(_mm256_add_pd(e1,prior1),_mm256_mul_pd(g1,o1));
  __m128d db=_mm_add_pd(lo(ne0),u);
#endif
  __m128d v=_mm_add_pd(_mm_add_pd(u,l),h);
#ifdef FUSE_BIAS
  v=(canonical||k!=0)?_mm_fmadd_pd(bias,prev,v):_mm_add_pd(v,_mm_mul_pd(bias,prev));
#else
  v=_mm_add_pd(v,_mm_mul_pd(bias,prev));
#endif
  unsigned kv=(unsigned)_mm_movemask_pd(_mm_cmple_pd(abs2(v),eight));
#if !defined(VTELEM) && !defined(R7_PAIR_POP32)
  unsigned bits=(unsigned)_mm_movemask_pd(v)^3u;
#endif
  __m128d y=_mm_or_pd(_mm_and_pd(v,sign),one),d0=_mm_sub_pd(db,y);
#ifdef WIDE
  ne=_mm512_mask_mov_pd(ne,3,_mm512_castpd128_pd512(d0));
  __m512d be=abs8(ne),bo=abs8(no);unsigned ke=_mm512_cmp_pd_mask(be,ce,_CMP_LE_OQ),ko=_mm512_cmp_pd_mask(bo,co,_CMP_LE_OQ);
#else
  ne0=_mm256_insertf128_pd(ne0,d0,0);
  __m256d be0=abs4(ne0),bo0=abs4(no0),be1=abs4(ne1),bo1=abs4(no1);
  __m256d ge0=_mm256_cmp_pd(be0,ce0,_CMP_LE_OQ),ge1=_mm256_cmp_pd(be1,ce1,_CMP_LE_OQ),go0=_mm256_cmp_pd(bo0,co0,_CMP_LE_OQ),go1=_mm256_cmp_pd(bo1,co1,_CMP_LE_OQ);
  unsigned allstate=(unsigned)_mm256_movemask_pd(_mm256_and_pd(_mm256_and_pd(ge0,ge1),_mm256_and_pd(go0,go1)));
  unsigned ke=255,ko=255;
  if(allstate!=15){ke=(unsigned)_mm256_movemask_pd(ge0)|((unsigned)_mm256_movemask_pd(ge1)<<4);ko=(unsigned)_mm256_movemask_pd(go0)|((unsigned)_mm256_movemask_pd(go1)<<4);}
#endif
#ifdef R7_PAIR_POP32
  __m128i bit=_mm_xor_si128(_mm_shuffle_epi32(_mm_srli_epi64(_mm_castpd_si128(v),63),_MM_SHUFFLE(3,1,2,0)),i1);
  __m128i outgoing=_mm_and_si128(_mm_srli_epi32(hv,27),i1);
  outgoing=_mm_and_si128(outgoing,_mm_cmpeq_epi32(nv,i28));
  __m128i pnext=_mm_sub_epi32(_mm_add_epi32(pv,bit),outgoing);
  /* Unsigned interval test is equivalent even for arbitrary initial uint32 values. */
  unsigned kp=(_mm_cmp_epu32_mask(nv,i27,_MM_CMPINT_LT)|
    _mm_cmp_epu32_mask(_mm_sub_epi32(pnext,i4),i20,_MM_CMPINT_LE))&3u;
#elif defined(VTELEM)
  U bit=us(1)-((U)v>>63),pnext=(pop+bit-((hist>>27)&us(1)&(U)(hn==us(28))))&us(UINT32_MAX);
  U goodp=(U)(hn<us(27))|((U)(pnext>=us(4))&(U)(pnext<=us(24)));
  unsigned kp=(unsigned)_mm_movemask_pd((__m128d)goodp);
#else
  unsigned p0n=pop[0]+(bits&1u)-(hn[0]==28?((hist[0]>>27)&1u):0),p1n=pop[1]+(bits>>1)-(hn[1]==28?((hist[1]>>27)&1u):0);
  unsigned pnext[2]={p0n,p1n};
  unsigned kp=(unsigned)(hn[0]<27||(p0n>=4&&p0n<=24))|((unsigned)(hn[1]<27||(p1n>=4&&p1n<=24))<<1);
#endif
  if((ku&kv&kp)!=3||(ke&ko)!=255){
   for(unsigned j=0;j<2;j++){
    if(!(ku&(1u<<j)))s[j].status=1;
    else if(!(kv&(1u<<j)))s[j].status=2;
    else{for(unsigned i=0;i<4;i++){if(!(ke&(1u<<(2*i+j)))){s[j].status=3;s[j].coord=2*i;break;}if(!(ko&(1u<<(2*i+j)))){s[j].status=3;s[j].coord=2*i+1;break;}}if(!s[j].status&&!(kp&(1u<<j)))s[j].status=4;}
   }break;
  }
#ifdef WIDE
  e=ne;o=no;pe=max8(pe,be);po=max8(po,bo);
#else
  e0=ne0;o0=no0;e1=ne1;o1=no1;pe0=max4(pe0,be0);po0=max4(po0,bo0);pe1=max4(pe1,be1);po1=max4(po1,bo1);
#endif
  vpeak=max2(vpeak,abs2(v));prev=y;
#ifdef R7_PAIR_POP32
  pv=pnext;hv=_mm_and_si128(_mm_or_si128(_mm_slli_epi32(hv,1),bit),hmask);
  nv=_mm_mask_add_epi32(nv,_mm_cmp_epu32_mask(nv,i28,_MM_CMPINT_LT),nv,i1);
  __mmask8 full=_mm_cmp_epi32_mask(nv,i28,_MM_CMPINT_EQ);
  mnv=_mm_mask_min_epu32(mnv,full,mnv,pv);mxv=_mm_mask_max_epu32(mxv,full,mxv,pv);
#elif defined(VTELEM)
  pop=pnext;hist=((hist<<1)|bit)&us(0xfffffff);hn+=((U)(hn<us(28))&us(1));
  U full=(U)(hn==us(28));minpop=sel(full,umin(minpop,pop),minpop);maxpop=sel(full,umax(maxpop,pop),maxpop);
  run=(run&(U)(last==bit))+us(1);last=bit;maxrun=umax(maxrun,run);ones+=bit;
#else
  for(unsigned j=0;j<2;j++){
   unsigned bit=(bits>>j)&1u;pop[j]=pnext[j];hist[j]=((hist[j]<<1)|bit)&0xfffffff;if(hn[j]<28)hn[j]++;
   if(hn[j]==28){if(pop[j]<minpop[j])minpop[j]=pop[j];if(pop[j]>maxpop[j])maxpop[j]=pop[j];}
   /* Run and count telemetry is accumulated from committed bytes. */
  }
#endif
#ifdef R7_PAIR_POP32
  if((k&7)==7){hist[0]=(uint32_t)_mm_cvtsi128_si32(hv);hist[1]=(uint32_t)_mm_extract_epi32(hv,1);}
#endif
  if((k&7)==7){for(unsigned j=0;j<2;j++){unsigned b=hist[j]&255u;out[j*out_stride+(k>>3)]=(uint8_t)b;tele_byte(b,&last[j],&run[j],&maxrun[j],&ones[j]);}}
 }
#ifdef R7_PAIR_POP32
 #define R7_STORE_PAIR(dst,src) do{(dst)[0]=(uint32_t)_mm_cvtsi128_si32(src);(dst)[1]=(uint32_t)_mm_extract_epi32(src,1);}while(0)
 R7_STORE_PAIR(hist,hv);R7_STORE_PAIR(hn,nv);R7_STORE_PAIR(pop,pv);R7_STORE_PAIR(minpop,mnv);R7_STORE_PAIR(maxpop,mxv);
 #undef R7_STORE_PAIR
#endif
 if(k&7){for(unsigned j=0;j<2;j++){unsigned nbit=k&7;out[j*out_stride+(k>>3)]=(uint8_t)(hist[j]<<(8-nbit));tele_bits(hist[j],nbit,&last[j],&run[j],&maxrun[j],&ones[j]);}}
 else if(k<n){out[k>>3]=0;out[out_stride+(k>>3)]=0;}
#ifdef WIDE
 save4(s,0,0,lo8(e));save4(s,0,4,hi8(e));save4(s,0,1,lo8(o));save4(s,0,5,hi8(o));save4(s,1,0,lo8(pe));save4(s,1,4,hi8(pe));save4(s,1,1,lo8(po));save4(s,1,5,hi8(po));
#else
 save4(s,0,0,e0);save4(s,0,4,e1);save4(s,0,1,o0);save4(s,0,5,o1);save4(s,1,0,pe0);save4(s,1,4,pe1);save4(s,1,1,po0);save4(s,1,5,po1);
#endif
 double vp[2],pr[2];_mm_storeu_pd(vp,vpeak);_mm_storeu_pd(pr,prev);
 for(unsigned j=0;j<2;j++){s[j].vpeak=vp[j];s[j].prev=pr[j];s[j].hist=hist[j];s[j].histn=hn[j];s[j].pop=pop[j];s[j].minpop=minpop[j];s[j].maxpop=maxpop[j];s[j].ones=ones[j];s[j].run=run[j];s[j].maxrun=maxrun[j];s[j].frames+=k;}
 return k;
}
