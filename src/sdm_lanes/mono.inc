/* One-channel kernels with a look-ahead of two decisions, for a channel that
 * has a processor to itself. Lane l = a + 2b holds the values for the two
 * decisions that are still open when a step starts: a is the outcome of the
 * last one, b of the one before it (0: +1, 1: -1). Every step settles b, so
 * that the open pair moves on. The arithmetic of a lane is that of
 * kernels.inc, whose comments on bounds and on the return value hold. */
#define ONE(p) _mm256_broadcast_sd(p)
#define TWOS _mm256_set1_epi64x(2)
/* Lanes for the settled b = sign of r2: old a becomes the new b. */
#define NEXT(r2) _mm256_ternarylogic_epi64(_mm256_srli_epi64(_mm256_castpd_si256(r2),62),TWOS, \
    _mm256_setr_epi64x(0,0,1,1),0xea)
/* The lane of settled a = sign of r1 and b = sign of r2. */
#define SETTLED(r1,r2) _mm256_ternarylogic_epi64(_mm256_srli_epi64(_mm256_castpd_si256(r2),62),TWOS, \
    _mm256_srli_epi64(_mm256_castpd_si256(r1),63),0xea)
#define LANE(v,k) _mm256_permutexvar_pd(k,v)
/* Both arguments hold a settled value in every lane. */
#define MONO_STEPS(...) \
  for (i=0;i<n;) { \
    const size_t end=n-i<64?n:i+64,at=i/64; \
    const unsigned spare=(unsigned)(at*64+64-end); \
    uint64_t bits=0; \
    for (;i<end;++i) { \
      __VA_ARGS__ \
      bits=2*bits+((unsigned)_mm256_movemask_pd(r1)&1u); \
    } \
    w[2*at]=~bits<<spare; \
  }

#define MONO_RESONATOR(NAME,F,G) \
int NAME(double *z,double *peak,const double *x,size_t n,uint64_t *w) \
{ \
  const __m256d q=OUTCOMES; \
  __m256d s0=ONE(z),s1=ONE(z+1),s2=ONE(z+2),s3=ONE(z+3),s4=ONE(z+4),s5=ONE(z+5),s6=ONE(z+6),s7=ONE(z+7); \
  __m256d r1=_mm256_setzero_pd(),r2=r1,ma=r1,mb=r1,mc=r1,md=r1,bad; \
  size_t i; \
  (void)peak; \
  MONO_STEPS( \
    const __m256d in=ONE(x+i);const __m256i k=NEXT(r2);const __m256i c=SETTLED(r1,r2); \
    __m256d v,t0,t2,t4,t6; \
    v=add(in,mul(ALL(F),s0)); \
    v=add(v,mul(ALL(F+1),s1)); \
    v=add(v,mul(ALL(F+2),s2)); \
    v=add(v,mul(ALL(F+3),s3)); \
    v=add(v,mul(ALL(F+4),s4)); \
    v=add(v,mul(ALL(F+5),s5)); \
    v=add(v,mul(ALL(F+6),s6)); \
    v=add(v,mul(ALL(F+7),s7)); \
    PEAK(ma,LANE(s0,c),LANE(s1,c)); \
    s0=LANE(s0,k);s1=LANE(s1,k); \
    PEAK(mb,s2,s3);PEAK(mc,s4,s5);PEAK(md,s6,s7); \
    t0=sub(add(sub(s0,mul(ALL(G),s1)),in),q); \
    t2=sub(add(s2,s1),mul(ALL(G+2),s3)); \
    t4=sub(add(s4,s3),mul(ALL(G+4),s5)); \
    t6=sub(add(s6,s5),mul(ALL(G+6),s7)); \
    s1=add(s1,s0);s3=add(s3,s2);s5=add(s5,s4);s7=add(s7,s6); \
    s0=t0;s2=t2;s4=t4;s6=t6; \
    r2=r1;r1=LANE(v,c); \
  ) \
  { \
    const __m256i c=SETTLED(r1,r2); \
    s0=LANE(s0,c);s1=LANE(s1,c); \
  } \
  _mm_storel_pd(z,_mm256_castpd256_pd128(s0));_mm_storel_pd(z+1,_mm256_castpd256_pd128(s1)); \
  _mm_storel_pd(z+2,_mm256_castpd256_pd128(s2));_mm_storel_pd(z+3,_mm256_castpd256_pd128(s3)); \
  _mm_storel_pd(z+4,_mm256_castpd256_pd128(s4));_mm_storel_pd(z+5,_mm256_castpd256_pd128(s5)); \
  _mm_storel_pd(z+6,_mm256_castpd256_pd128(s6));_mm_storel_pd(z+7,_mm256_castpd256_pd128(s7)); \
  bad=_mm256_cmp_pd(ma,_mm256_broadcast_pd((const __m128d *)(const void *)iq_cap),_CMP_NLE_UQ); \
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mb,_mm256_broadcast_pd((const __m128d *)(const void *)(iq_cap+2)),_CMP_NLE_UQ)); \
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mc,_mm256_broadcast_pd((const __m128d *)(const void *)(iq_cap+4)),_CMP_NLE_UQ)); \
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(md,_mm256_broadcast_pd((const __m128d *)(const void *)(iq_cap+6)),_CMP_NLE_UQ)); \
  return !_mm256_movemask_pd(bad); \
}
MONO_RESONATOR(LANES_NAME(dsd64_mono),iq64_f,iq64_g)
MONO_RESONATOR(LANES_NAME(dsd128_mono),iq128_f,iq128_g)

int LANES_NAME(dsd1024_mono)(double *z,double *peak,const double *x,size_t n,uint64_t *w)
{
  static const double cap[8]={0x1p10,0x1p12,0x1p15,0x1p18,0x1p21,0x1p24,0x1p27,0x1p30};
  const __m256d q=OUTCOMES,bias=_mm256_setr_pd(TREE_BIAS,-TREE_BIAS,TREE_BIAS,-TREE_BIAS);
  __m256d s0=ONE(z),s1=ONE(z+1),s2=ONE(z+2),s3=ONE(z+3),s4=ONE(z+4),s5=ONE(z+5),s6=ONE(z+6),s7=ONE(z+7);
  __m256d r1=ONE(z+8),r2=r1,ma=_mm256_setr_pd(peak[0],peak[1],peak[0],peak[1]),
    mb=_mm256_setr_pd(peak[2],peak[3],peak[2],peak[3]),mc=_mm256_setr_pd(peak[4],peak[5],peak[4],peak[5]),
    md=_mm256_setr_pd(peak[6],peak[7],peak[6],peak[7]),mv=ONE(peak+8),bad;
  size_t i;
  MONO_STEPS(
    const __m256d in=ONE(x+i);const __m256i k=NEXT(r2);const __m256i c=SETTLED(r1,r2);
    __m256d v,p0,p1,p2,p3,t0,t2,t4,t6;
    p0=add(mul(ALL(tree_a),s0),mul(ALL(tree_a+1),s1));
    p1=add(mul(ALL(tree_a+2),s2),mul(ALL(tree_a+3),s3));
    p2=add(mul(ALL(tree_a+4),s4),mul(ALL(tree_a+5),s5));
    p3=add(mul(ALL(tree_a+6),s6),mul(ALL(tree_a+7),s7));
    v=add(add(add(in,add(p0,p1)),add(p2,p3)),bias);
    PEAK(ma,LANE(s0,c),LANE(s1,c));
    s0=LANE(s0,k);s1=LANE(s1,k);
    t0=sub(add(sub(s0,mul(ALL(tree_g),s1)),in),q);
    t2=sub(add(s2,s1),mul(ALL(tree_g+2),s3));
    t4=sub(add(s4,s3),mul(ALL(tree_g+4),s5));
    t6=sub(add(s6,s5),mul(ALL(tree_g+6),s7));
    s1=add(s1,s0);s3=add(s3,s2);s5=add(s5,s4);s7=add(s7,s6);
    PEAK(mb,t2,s3);PEAK(mc,t4,s5);PEAK(md,t6,s7);
    s0=t0;s2=t2;s4=t4;s6=t6;
    r2=r1;r1=LANE(v,c);
    PEAK(mv,r1,r1);
  )
  {
    const __m256i c=SETTLED(r1,r2);
    s0=LANE(s0,c);s1=LANE(s1,c);
  }
  /* ma saw the states before each step: the last ones, and not the first. */
  PEAK(ma,s0,s1);
  _mm_storel_pd(z,_mm256_castpd256_pd128(s0));_mm_storel_pd(z+1,_mm256_castpd256_pd128(s1));
  _mm_storel_pd(z+2,_mm256_castpd256_pd128(s2));_mm_storel_pd(z+3,_mm256_castpd256_pd128(s3));
  _mm_storel_pd(z+4,_mm256_castpd256_pd128(s4));_mm_storel_pd(z+5,_mm256_castpd256_pd128(s5));
  _mm_storel_pd(z+6,_mm256_castpd256_pd128(s6));_mm_storel_pd(z+7,_mm256_castpd256_pd128(s7));
  z[8]=_mm256_cvtsd_f64(r1)<0?-1.:1.;
  _mm_storeu_pd(peak,_mm256_castpd256_pd128(ma));_mm_storeu_pd(peak+2,_mm256_castpd256_pd128(mb));
  _mm_storeu_pd(peak+4,_mm256_castpd256_pd128(mc));_mm_storeu_pd(peak+6,_mm256_castpd256_pd128(md));
  _mm_storel_pd(peak+8,_mm256_castpd256_pd128(mv));
  bad=_mm256_cmp_pd(ma,_mm256_broadcast_pd((const __m128d *)(const void *)cap),_CMP_NLE_UQ);
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mb,_mm256_broadcast_pd((const __m128d *)(const void *)(cap+2)),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mc,_mm256_broadcast_pd((const __m128d *)(const void *)(cap+4)),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(md,_mm256_broadcast_pd((const __m128d *)(const void *)(cap+6)),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mv,_mm256_set1_pd(8.),_CMP_NLE_UQ));
  return !_mm256_movemask_pd(bad);
}
