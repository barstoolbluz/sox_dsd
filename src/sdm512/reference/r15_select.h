/* R14 experimental exact four-lane specialization of the bounded pure
 * full-commit planner. R11 eight-step low-state and population certificates
 * applied to the existing four-lane layout. The parent header is unchanged. */
static inline __mmask8 r9_four_abs_le(__m256d x,double b){return _mm256_cmp_pd_mask(_mm256_andnot_pd(_mm256_set1_pd(-0.),x),_mm256_set1_pd(b),_CMP_LE_OQ);}
static inline double r9_four_max(unsigned m,__m256d x){x=_mm256_mask_mov_pd(_mm256_set1_pd(-INFINITY),(__mmask8)m,x);x=_mm256_max_pd(x,_mm256_permute2f128_pd(x,x,1));x=_mm256_max_pd(x,_mm256_permute_pd(x,5));return _mm_cvtsd_f64(_mm256_castpd256_pd128(x));}
static inline double r9_four_min(unsigned m,__m256d x){x=_mm256_mask_mov_pd(_mm256_set1_pd(INFINITY),(__mmask8)m,x);x=_mm256_min_pd(x,_mm256_permute2f128_pd(x,x,1));x=_mm256_min_pd(x,_mm256_permute_pd(x,5));return _mm_cvtsd_f64(_mm256_castpd256_pd128(x));}
static inline unsigned r9_four_top_min(__m256d a,__m256d b,unsigned m0,unsigned m1,__m256i hi,__m256i lo,unsigned depth){
 double ar=r9_four_min(m0,a),br=r9_four_min(m1,b),r=ar<br?ar:br;unsigned x=(unsigned)_mm256_cmp_pd_mask(a,_mm256_set1_pd(r),_CMP_EQ_OQ)&m0,y=(unsigned)_mm256_cmp_pd_mask(b,_mm256_set1_pd(r),_CMP_EQ_OQ)&m1;
 if(!x&&!y)return 8;
 if(__builtin_popcount(x)+__builtin_popcount(y)==1)return x?(unsigned)__builtin_ctz(x):4u+(unsigned)__builtin_ctz(y);
 unsigned mask=x?x:y,side=x?0:4;uint64_t l[4],h[4];_mm256_storeu_si256((__m256i*)l,lo);_mm256_storeu_si256((__m256i*)h,hi);unsigned best=(unsigned)__builtin_ctz(mask);
 for(unsigned j=best+1;j<4;j++)if((mask&(1u<<j))&&((depth>=64&&h[j]<h[best])||((depth<64||h[j]==h[best])&&l[j]<l[best])))best=j;
 return side+best;
}
/* Rank prefix is monotone over nonnegative finite binary64 costs.
 * Select top four using a bitonic split; only a strict prefix boundary
 * permits selection. Exact tie-aware scalar fallback remains authoritative.
 * No cost arithmetic is changed. */
static inline __m256i r15_stage(__m256i r,__m256i o,unsigned char m){
 return _mm256_mask_max_epu32(_mm256_min_epu32(r,o),m,r,o);
}
static inline unsigned r15_select(__m256d a,__m256d b,unsigned m0,unsigned m1,unsigned width,uint64_t indices[4]){
 unsigned n0=__builtin_popcount(m0),n1=__builtin_popcount(m1),n=n0+n1;
 const __m256i lane=_mm256_setr_epi64x(0,1,2,3);
 if(n<=width){_mm256_mask_compressstoreu_epi64(indices,m0,lane);_mm256_mask_compressstoreu_epi64(indices+n0,m1,_mm256_add_epi64(lane,_mm256_set1_epi64x(4)));return n;}
 if(width!=4)return 0;
 __m128i x=_mm256_cvtepi64_epi32(_mm256_srli_epi64(_mm256_castpd_si256(a),35));
 __m128i y=_mm256_cvtepi64_epi32(_mm256_srli_epi64(_mm256_castpd_si256(b),35));
 __m256i r=_mm256_inserti128_si256(_mm256_castsi128_si256(x),y,1);
 r=_mm256_or_si256(_mm256_and_si256(_mm256_slli_epi32(r,3),_mm256_set1_epi32(0x7fffffff)),_mm256_setr_epi32(0,1,2,3,4,5,6,7));
 r=_mm256_mask_mov_epi32(_mm256_set1_epi32(-1),m0|(m1<<4),r);
 r=r15_stage(r,_mm256_shuffle_epi32(r,0xb1),0x66);
 r=r15_stage(r,_mm256_shuffle_epi32(r,0x4e),0x3c);
 r=r15_stage(r,_mm256_shuffle_epi32(r,0xb1),0x5a);
 __m128i l=_mm256_castsi256_si128(r),h=_mm256_extracti128_si256(r,1);
 __m128i low=_mm_min_epu32(l,h),high=_mm_max_epu32(l,h);
 __m128i mx=_mm_max_epu32(low,_mm_shuffle_epi32(low,0x4e)),mn=_mm_min_epu32(high,_mm_shuffle_epi32(high,0x4e));
 mx=_mm_max_epu32(mx,_mm_shuffle_epi32(mx,0xb1));mn=_mm_min_epu32(mn,_mm_shuffle_epi32(mn,0xb1));
 if(((uint32_t)_mm_cvtsi128_si32(mx)>>3)>=((uint32_t)_mm_cvtsi128_si32(mn)>>3))return 0;
 _mm256_storeu_si256((__m256i*)indices,_mm256_cvtepu32_epi64(_mm_and_si128(low,_mm_set1_epi32(7))));return 4;
}

/* Exact pure-objective, full-commit planner. If every lane has a legal
 * child and the largest of the lane-local minima is strictly less than
 * every rejected rank, those minima are the exact top-W set. They can
 * stay in place; no global sort or cross-lane state permutations needed.
 * Equal boundary ranks use the original key-aware selection. */
static int r9_guarded_plan(const beam_cfg *c,const beam_state *s,const double *x,uint64_t pos,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 struct {__m256d s[8],cost;} f={0};for(unsigned j=0;j<8;j++)f.s[j]=_mm256_set1_pd(s->s.s[j]);
 __m256i lo=_mm256_setzero_si256(),hi=lo,hist=_mm256_set1_epi64x(s->hist);
 const __m256i one=_mm256_set1_epi64x(1),hm=_mm256_set1_epi64x(PMASK),lane=_mm256_setr_epi64x(0,1,2,3);
 const __m256d inf=_mm256_set1_pd(INFINITY);unsigned n=1;int guarded=0,lowguard=0,popguard=0;
 for(unsigned depth=0;depth<c->h;depth++){
  const double *k=c->factor_k[depth];__m256d v=_mm256_set1_pd(x[depth]),t=_mm256_set1_pd(0.);
  for(unsigned j=0;j<8;j++){__m256d z=_mm256_set1_pd(c->c.a[j])*f.s[j];v=v+z;t=t+_mm256_set1_pd(k[j])*z;}
  __m256d base=(f.s[0]-_mm256_set1_pd(c->c.g[0])*f.s[1])+_mm256_set1_pd(x[depth]),common[8];
  unsigned active=(1u<<n)-1,valid=active&r9_four_abs_le(v,c->c.v_cap);
  /* At an eight-step boundary, prove that every possible continuation
   * from every active parent remains inside the high-coordinate bounds.
   * If the proof is unavailable, use ordinary checks at every depth. */
  if(!(depth&7u)){
   guarded=1;
   for(unsigned j=2;j<8;j++)if((r9_four_abs_le(f.s[j],c->safe8[j])&active)!=active){guarded=0;break;}
   /* Same conservative proof and outward thresholds as R11. */
   lowguard=((r9_four_abs_le(f.s[0],c->safe8[0])&r9_four_abs_le(f.s[1],c->safe8[1])&active)==active);
   __m256i tail=_mm256_popcnt_epi64(_mm256_and_si256(hist,_mm256_set1_epi64x((1u<<20)-1)));
   popguard=(_mm256_cmple_epu64_mask(_mm256_sub_epi64(tail,_mm256_set1_epi64x(4)),_mm256_set1_epi64x(12))&active)==active;
  }
  for(unsigned j=1;j<8;j++){common[j]=f.s[j]+f.s[j-1];if(!(j&1))common[j]=common[j]-_mm256_set1_pd(c->c.g[j/2])*f.s[j+1];}
  if(!lowguard)valid&=r9_four_abs_le(common[1],c->c.cap[1]);
  if(!guarded)for(unsigned j=2;j<8;j++)valid&=r9_four_abs_le(common[j],c->c.cap[j]);
  __m256i h0=_mm256_and_si256(_mm256_slli_epi64(hist,1),hm),h1=_mm256_or_si256(h0,one);
  __m256d d[2],cost[2];unsigned ok[2];
  unsigned pop0=255u,pop1=255u;
  if(!popguard&&pos+depth>=27){
   __m256i pc=_mm256_popcnt_epi64(h0);
   const __m256i twenty=_mm256_set1_epi64x(20);
   pop0=_mm256_cmple_epu64_mask(_mm256_sub_epi64(pc,_mm256_set1_epi64x(4)),twenty);
   pop1=_mm256_cmple_epu64_mask(_mm256_sub_epi64(pc,_mm256_set1_epi64x(3)),twenty);
  }
  for(unsigned bit=0;bit<2;bit++){
   double y=bit?1.:-1.;d[bit]=base-_mm256_set1_pd(y);__m256d e=_mm256_set1_pd(y)-v,q=e+t;
   cost[bit]=f.cost+(_mm256_set1_pd(c->factor_d[depth])*q)*q;
   /* The loader's magnitude restriction proves finite cost for every
    * legal parent and admissible input. Invalid lanes remain masked. */
   ok[bit]=valid&(bit?pop1:pop0);if(!lowguard)ok[bit]&=r9_four_abs_le(d[bit],c->c.cap[0]);
  }
  *nodes+=2*n;
  if(!(ok[0]|ok[1])){*failed_depth=depth;return 0;}
  __m256i add=_mm256_set1_epi64x((long long)(UINT64_C(1)<<(depth%64)));
  __m256i lo1=depth<64?_mm256_or_si256(lo,add):lo,hi1=depth>=64?_mm256_or_si256(hi,add):hi;
  if(depth+1==c->h){unsigned z=r9_four_top_min(cost[0],cost[1],ok[0],ok[1],hi,lo,depth),i=z&3;if(z>=8)return -1;uint64_t l[4],h[4];_mm256_storeu_si256((__m256i*)l,z<4?lo:lo1);_mm256_storeu_si256((__m256i*)h,z<4?hi:hi1);result[0]=l[i];result[1]=h[i];return 1;}
  if(n==c->width&&(ok[0]|ok[1])==active){
   __m256d a=_mm256_mask_mov_pd(inf,(__mmask8)ok[0],cost[0]),b=_mm256_mask_mov_pd(inf,(__mmask8)ok[1],cost[1]);
   unsigned take=(unsigned)_mm256_cmp_pd_mask(b,a,_CMP_LT_OQ)&active;
   __m256d small=_mm256_min_pd(a,b),large=_mm256_max_pd(a,b);
   double high=r9_four_max((__mmask8)active,small);
   if(!((unsigned)_mm256_cmp_pd_mask(large,_mm256_set1_pd(high),_CMP_LE_OQ)&active)){
    lo=_mm256_mask_mov_epi64(lo,(__mmask8)take,lo1);hi=_mm256_mask_mov_epi64(hi,(__mmask8)take,hi1);hist=_mm256_mask_mov_epi64(h0,(__mmask8)take,h1);
    f.s[0]=_mm256_mask_mov_pd(d[0],(__mmask8)take,d[1]);for(unsigned j=1;j<8;j++)f.s[j]=common[j];f.cost=small;continue;
   }
   /* A second child can displace a local minimum only if strictly cheaper.
    * Once inserted, it cannot be displaced by a later second child (the
    * latter ranks are nondecreasing). Preserve lanes except at holes. */
#ifndef R15_NETWORK_ONLY
   double low=r9_four_min((__mmask8)active,large);
   if(low<high){
    unsigned keep=active,second=0,avail=active;int tie=0;
    while(low<high){
     unsigned i=(unsigned)__builtin_ctz((unsigned)_mm256_cmp_pd_mask(large,_mm256_set1_pd(low),_CMP_EQ_OQ)&avail);
     unsigned j=(unsigned)__builtin_ctz((unsigned)_mm256_cmp_pd_mask(small,_mm256_set1_pd(high),_CMP_EQ_OQ)&keep);
     second|=1u<<i;avail&=~(1u<<i);keep&=~(1u<<j);
     double prevhigh=high,prevlow=low;
     high=r9_four_max((__mmask8)keep,small);
     low=r9_four_min((__mmask8)avail,large);
     if(high==prevhigh||low==prevlow){tie=1;break;}
    }
    if(!tie&&low!=high){
     const __m256i four=_mm256_set1_epi64x(4);
     __m256i idx=_mm256_mask_add_epi64(lane,(__mmask8)take,lane,four);
     __m256i other=_mm256_xor_si256(idx,four);
     unsigned holes=active&~keep;
     idx=_mm256_mask_expand_epi64(idx,(__mmask8)holes,_mm256_maskz_compress_epi64((__mmask8)second,other));
     lo=_mm256_permutex2var_epi64(lo,idx,lo1);hi=_mm256_permutex2var_epi64(hi,idx,hi1);hist=_mm256_permutex2var_epi64(h0,idx,h1);
     f.s[0]=_mm256_permutex2var_pd(d[0],idx,d[1]);for(unsigned j=1;j<8;j++)f.s[j]=_mm256_permutexvar_pd(idx,common[j]);f.cost=_mm256_permutex2var_pd(cost[0],idx,cost[1]);continue;
    }
   }
#endif
  }
  uint64_t indices[4]={0};unsigned m0=ok[0],m1=ok[1],nb=r15_select(cost[0],cost[1],m0,m1,c->width,indices);
  if(!nb)while(nb<c->width&&(m0|m1)){unsigned z=r9_four_top_min(cost[0],cost[1],m0,m1,hi,lo,depth);if(z>=8)return -1;indices[nb++]=z;if(z<4)m0&=~(1u<<z);else m1&=~(1u<<(z-4));}
  __m256i idx=_mm256_loadu_si256((const __m256i*)indices);
  lo=_mm256_permutex2var_epi64(lo,idx,lo1);hi=_mm256_permutex2var_epi64(hi,idx,hi1);hist=_mm256_permutex2var_epi64(h0,idx,h1);
  f.s[0]=_mm256_permutex2var_pd(d[0],idx,d[1]);for(unsigned j=1;j<8;j++)f.s[j]=_mm256_permutexvar_pd(idx,common[j]);f.cost=_mm256_permutex2var_pd(cost[0],idx,cost[1]);n=nb;
  (void)lane;
 }
 return 0;
}
#undef plan
#define plan r9_guarded_plan
