/* The R15 planner of r15_select.h with an earlier start of each depth, for
 * one or two independent channels. The ordered sums v and t of every child
 * are computed before the selection that decides which children survive, so
 * the selection picks finished sums instead of starting them. Two channels
 * run in turns in one instruction stream. Costs, bounds, selection and ties
 * are those of r9_guarded_plan; the winner's last state is the state that
 * the committed recurrence reaches, because both use the same operations in
 * the same order.
 *
 * Any uncommon event (an exhausted search, or a last-depth or boundary tie
 * that the reference refuses) returns 0 for the channel and changes nothing:
 * the caller repeats that block with the reference planner. */
#define LANE static inline __attribute__((always_inline))
typedef struct {
  __m256d s0,s1,s2,s3,s4,s5,s6,s7,v,t,cost;
  __m256i lo,hi,hist;
  unsigned active;
  int guarded,lowguard,popguard;
  uint64_t nodes;
} beam_lane;

LANE unsigned within(__m256d x,double b)
{return _mm256_cmp_pd_mask(_mm256_andnot_pd(_mm256_set1_pd(-0.),x),_mm256_set1_pd(b),_CMP_LE_OQ);}
#define FOUR(p) _mm256_set1_pd(p)

LANE void lane_enter(beam_lane *f,const lsx_sdm512_state *st,double x)
{
  const double *a=r15_config.c.a,*k=r15_config.factor_k[0];
  double v=x,t=0.;
  for (unsigned j=0;j<8;++j) {const double z=a[j]*st->z[j];v=v+z;t=t+k[j]*z;}
  f->s0=FOUR(st->z[0]);f->s1=FOUR(st->z[1]);f->s2=FOUR(st->z[2]);f->s3=FOUR(st->z[3]);
  f->s4=FOUR(st->z[4]);f->s5=FOUR(st->z[5]);f->s6=FOUR(st->z[6]);f->s7=FOUR(st->z[7]);
  f->v=FOUR(v);f->t=FOUR(t);f->cost=_mm256_setzero_pd();
  f->lo=f->hi=_mm256_setzero_si256();f->hist=_mm256_set1_epi64x(st->history);
  f->active=1;f->guarded=f->lowguard=f->popguard=0;f->nodes=0;
}

/* The four cheapest of eight legal children, as reference indices. 0 if the
 * 28-bit cost prefixes do not separate them. */
LANE unsigned lane_select(__m256d a,__m256d b,__m256i *index)
{
  /* child of 32-bit element i; the upper halves of the costs, low bits replaced */
  const __m256i child=_mm256_setr_epi32(0,1,4,5,2,3,6,7);
  __m256i r=_mm256_castps_si256(_mm256_shuffle_ps(_mm256_castpd_ps(a),_mm256_castpd_ps(b),0xdd));
  __m128i l,h,low,high,top;
  __m256i u;
  r=_mm256_ternarylogic_epi32(r,child,_mm256_set1_epi32(7),0xd8);
  r=r15_stage(r,_mm256_shuffle_epi32(r,0xb1),0x66);
  r=r15_stage(r,_mm256_shuffle_epi32(r,0x4e),0x3c);
  r=r15_stage(r,_mm256_shuffle_epi32(r,0xb1),0x5a);
  l=_mm256_castsi256_si128(r);h=_mm256_extracti128_si256(r,1);
  low=_mm_min_epu32(l,h);high=_mm_max_epu32(l,h);
  *index=_mm256_cvtepu32_epi64(_mm_and_si128(low,_mm_set1_epi32(7)));
  /* largest low key and, complemented, smallest high key */
  u=_mm256_inserti128_si256(_mm256_castsi128_si256(low),_mm_andnot_si128(high,_mm_set1_epi32(-1)),1);
  u=_mm256_max_epu32(u,_mm256_shuffle_epi32(u,0x4e));
  u=_mm256_max_epu32(u,_mm256_shuffle_epi32(u,0xb1));
  top=_mm256_extracti128_si256(u,1);
  return ((uint32_t)_mm_cvtsi128_si32(_mm256_castsi256_si128(u))>>3)<((~(uint32_t)_mm_cvtsi128_si32(top))>>3);
}

/* One depth. Returns 1, or 0 to give the block back to the reference. At the
 * last depth the winner's decisions and state are stored. */
LANE int lane_depth(beam_lane *f,const double *x,unsigned depth,uint64_t pos,
    uint64_t chosen[2],lsx_sdm512_state *out)
{
  const beam_cfg *c=&r15_config;
  const double *a=c->c.a,*g=c->c.g,*k=c->factor_k[depth+1<96?depth+1:0];
  const __m256d s0=f->s0,s1=f->s1,s2=f->s2,s3=f->s3,s4=f->s4,s5=f->s5,s6=f->s6,s7=f->s7;
  const __m256i one=_mm256_set1_epi64x(1);
  __m256d n1,n2,n3,n4,n5,n6,n7,base,d0,d1,cost0,cost1,q0,q1,v0,v1,t0,t1,z;
  __m256i h0,lo1,hi1,index;
  unsigned ok,valid=f->active&within(f->v,c->c.v_cap),ok0,ok1;
  if (!(depth&7u)) {
    const __m256i tail=_mm256_popcnt_epi64(_mm256_and_si256(f->hist,_mm256_set1_epi64x((1u<<20)-1)));
    const unsigned on=f->active;
    f->guarded=(within(s2,c->safe8[2])&within(s3,c->safe8[3])&within(s4,c->safe8[4])&
        within(s5,c->safe8[5])&within(s6,c->safe8[6])&within(s7,c->safe8[7])&on)==on;
    f->lowguard=(within(s0,c->safe8[0])&within(s1,c->safe8[1])&on)==on;
    f->popguard=(_mm256_cmple_epu64_mask(_mm256_sub_epi64(tail,_mm256_set1_epi64x(4)),_mm256_set1_epi64x(12))&on)==on;
  }
  q0=_mm256_add_pd(_mm256_sub_pd(FOUR(-1.),f->v),f->t);
  q1=_mm256_add_pd(_mm256_sub_pd(FOUR(1.),f->v),f->t);
  cost0=_mm256_add_pd(f->cost,_mm256_mul_pd(_mm256_mul_pd(FOUR(c->factor_d[depth]),q0),q0));
  cost1=_mm256_add_pd(f->cost,_mm256_mul_pd(_mm256_mul_pd(FOUR(c->factor_d[depth]),q1),q1));
  base=_mm256_add_pd(_mm256_sub_pd(s0,_mm256_mul_pd(FOUR(g[0]),s1)),FOUR(x[depth]));
  n1=_mm256_add_pd(s1,s0);
  n2=_mm256_sub_pd(_mm256_add_pd(s2,s1),_mm256_mul_pd(FOUR(g[1]),s3));
  n3=_mm256_add_pd(s3,s2);
  n4=_mm256_sub_pd(_mm256_add_pd(s4,s3),_mm256_mul_pd(FOUR(g[2]),s5));
  n5=_mm256_add_pd(s5,s4);
  n6=_mm256_sub_pd(_mm256_add_pd(s6,s5),_mm256_mul_pd(FOUR(g[3]),s7));
  n7=_mm256_add_pd(s7,s6);
  d0=_mm256_sub_pd(base,FOUR(-1.));d1=_mm256_sub_pd(base,FOUR(1.));
  h0=_mm256_and_si256(_mm256_slli_epi64(f->hist,1),_mm256_set1_epi64x(PMASK));
  if (!f->guarded)
    valid&=within(n2,c->c.cap[2])&within(n3,c->c.cap[3])&within(n4,c->c.cap[4])&
        within(n5,c->c.cap[5])&within(n6,c->c.cap[6])&within(n7,c->c.cap[7]);
  if (!f->lowguard) valid&=within(n1,c->c.cap[1]);
  ok0=ok1=valid;
  if (!f->popguard && pos+depth>=27) {
    const __m256i pc=_mm256_popcnt_epi64(h0),twenty=_mm256_set1_epi64x(20);
    ok0&=_mm256_cmple_epu64_mask(_mm256_sub_epi64(pc,_mm256_set1_epi64x(4)),twenty);
    ok1&=_mm256_cmple_epu64_mask(_mm256_sub_epi64(pc,_mm256_set1_epi64x(3)),twenty);
  }
  if (!f->lowguard) {
    ok0&=within(d0,c->c.cap[0]);
    ok1&=within(d1,c->c.cap[0]);
  }
  ok=ok0|ok1<<4;
  f->nodes+=2*(unsigned)__builtin_popcount(f->active);
  if (!ok) return 0;
  {
    const __m256i bit=_mm256_set1_epi64x((long long)(UINT64_C(1)<<(depth%64)));
    lo1=depth<64?_mm256_or_si256(f->lo,bit):f->lo;
    hi1=depth>=64?_mm256_or_si256(f->hi,bit):f->hi;
  }
  if (depth==95) {
    const unsigned w=r9_four_top_min(cost0,cost1,ok0,ok1,f->hi,f->lo,depth),i=w&3;
    double lane[4];uint64_t word[4];
    if (w>=8) return 0;
#define LAST(j,v) _mm256_storeu_pd(lane,v);out->z[j]=lane[i];if (!(fabs(lane[i])<=c->c.cap[j])) return 0
    LAST(0,w<4?d0:d1);LAST(1,n1);LAST(2,n2);LAST(3,n3);LAST(4,n4);LAST(5,n5);LAST(6,n6);LAST(7,n7);
#undef LAST
    _mm256_storeu_si256((__m256i *)(void *)word,w<4?f->lo:lo1);chosen[0]=word[i];
    _mm256_storeu_si256((__m256i *)(void *)word,w<4?f->hi:hi1);chosen[1]=word[i];
    _mm256_storeu_si256((__m256i *)(void *)word,h0);out->history=(uint32_t)word[i]|(w>>2);
    out->samples=pos+96;
    return 1;
  }
  if (__builtin_expect(ok!=255 || !lane_select(cost0,cost1,&index),0)) {
    uint64_t indices[4]={0};
    unsigned m0=ok0,m1=ok1,n=r15_select(cost0,cost1,m0,m1,4,indices);
    if (!n) while (n<4 && (m0|m1)) {
      const unsigned w=r9_four_top_min(cost0,cost1,m0,m1,f->hi,f->lo,depth);
      if (w>=8) return 0;
      indices[n++]=w;
      if (w<4) m0&=~(1u<<w); else m1&=~(1u<<(w-4));
    }
    f->active=(1u<<n)-1;
    index=_mm256_loadu_si256((const __m256i *)(const void *)indices);
  }
  /* v and t of the children at the next depth, in the order of the planner.
   * Only the first term depends on the decision. */
#define CHILD(j,n) z=_mm256_mul_pd(FOUR(a[j]),n);v0=_mm256_add_pd(v0,z);v1=_mm256_add_pd(v1,z); \
  z=_mm256_mul_pd(FOUR(k[j]),z);t0=_mm256_add_pd(t0,z);t1=_mm256_add_pd(t1,z)
  t0=_mm256_mul_pd(FOUR(a[0]),d0);t1=_mm256_mul_pd(FOUR(a[0]),d1);
  v0=_mm256_add_pd(FOUR(x[depth+1]),t0);v1=_mm256_add_pd(FOUR(x[depth+1]),t1);
  t0=_mm256_mul_pd(FOUR(k[0]),t0);t1=_mm256_mul_pd(FOUR(k[0]),t1);
  CHILD(1,n1);CHILD(2,n2);CHILD(3,n3);CHILD(4,n4);CHILD(5,n5);CHILD(6,n6);CHILD(7,n7);
#undef CHILD
  /* The sums that the next selection waits for come first. */
  f->v=_mm256_permutex2var_pd(v0,index,v1);f->t=_mm256_permutex2var_pd(t0,index,t1);
  f->cost=_mm256_permutex2var_pd(cost0,index,cost1);
  f->s0=_mm256_permutex2var_pd(d0,index,d1);
  f->s1=_mm256_permutexvar_pd(index,n1);f->s2=_mm256_permutexvar_pd(index,n2);
  f->s3=_mm256_permutexvar_pd(index,n3);f->s4=_mm256_permutexvar_pd(index,n4);
  f->s5=_mm256_permutexvar_pd(index,n5);f->s6=_mm256_permutexvar_pd(index,n6);
  f->s7=_mm256_permutexvar_pd(index,n7);
  f->lo=_mm256_permutex2var_epi64(f->lo,index,lo1);
  f->hi=_mm256_permutex2var_epi64(f->hi,index,hi1);
  f->hist=_mm256_permutex2var_epi64(h0,index,_mm256_or_si256(h0,one));
  return 1;
}

/* st, x, chosen, nodes: one entry per channel. Bit c of the result: channel c
 * is planned and st[c] holds its state after the 96 decisions. */
unsigned lsx_sdm512_lanes_plan(unsigned channels,lsx_sdm512_state *const st[2],
    const double *const x[2],uint64_t chosen[2][2],uint64_t nodes[2])
{
  lsx_sdm512_state next[2];
  beam_lane f,h;
  unsigned depth,on=1;
  lane_enter(&f,st[0],x[0][0]);
  if (channels==2) {
    const uint64_t pf=st[0]->samples,ph=st[1]->samples;
    lane_enter(&h,st[1],x[1][0]);
    on=3;
    for (depth=0;depth<96 && on==3;++depth) {
      if (!lane_depth(&f,x[0],depth,pf,chosen[0],&next[0])) on&=~1u;
      if (!lane_depth(&h,x[1],depth,ph,chosen[1],&next[1])) on&=~2u;
    }
    /* A channel that fell out stops the pair; the other is repeated too. */
    if (on!=3) return 0;
    *st[1]=next[1];nodes[1]=h.nodes;
  } else {
    const uint64_t pf=st[0]->samples;
    for (depth=0;depth<96;++depth)
      if (!lane_depth(&f,x[0],depth,pf,chosen[0],&next[0])) return 0;
  }
  *st[0]=next[0];nodes[0]=f.nodes;
  return on;
}
