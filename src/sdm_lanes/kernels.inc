/* Two-channel kernels for the DSD64/128 switched resonator, the DSD256 R5
 * controller and the DSD1024 tree-sum controller.
 *
 * A one-bit modulator is a serial recurrence: the next state needs the
 * decision, and the decision needs a long ordered sum over the state. These
 * kernels start each step before its predecessor's decision is known. Every
 * value that depends on that decision is computed for both outcomes, in two
 * adjacent lanes (lane 0: +1, lane 1: -1); the decision then picks a lane.
 * Both outcomes use the operations of the reference kernel in the reference
 * order, so the picked lane holds the reference's words bit for bit. The
 * second channel uses the upper half of each vector.
 *
 * Bounds are checked after a call, from exact running maxima of the picked
 * values. A kernel returns 0, and its outputs must be dropped, if any value
 * was outside the bounds of the ordinary path; the caller then repeats the
 * block with the reference kernel, which also reports failures. The caller
 * has checked the state and that every input is finite and inside its bound.
 * No product may be fused with a sum (-ffp-contract=off). */
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
#include "../dsd_sdm_lanes.h"

#define add _mm256_add_pd
#define sub _mm256_sub_pd
#define mul _mm256_mul_pd
#define ALL(p) _mm256_broadcast_sd(p)
/* The lane of each channel that a sign word selects. */
#define CTL(r) _mm256_srli_epi64(_mm256_castpd_si256(r),62)
#define PICK(v,k) _mm256_permutevar_pd(v,k)
/* A maximum of magnitudes. Lane 0 follows a, lane 1 follows b; both hold a
 * picked value in every lane of its channel. */
#ifdef LANES_AVX512
#define PEAK(m,a,b) m=_mm256_range_pd(m,_mm256_blend_pd(a,b,10),11)
#else
#define PEAK(m,a,b) m=_mm256_max_pd(m,_mm256_andnot_pd(_mm256_set1_pd(-0.),_mm256_blend_pd(a,b,10)))
#endif
#define BOTH(p) _mm256_setr_pd((p)[0],(p)[0],(p)[1],(p)[1])
#define PAIR(a,b) _mm256_setr_pd((a)[0],(b)[0],(a)[1],(b)[1])
#define INPUT _mm256_insertf128_pd(_mm256_castpd128_pd256(_mm_loaddup_pd(x+i)),_mm_loaddup_pd(y+i),1)
#define OUTCOMES _mm256_setr_pd(1.,-1.,1.,-1.)

static inline void put(double *p,__m256d v)
{
  _mm_storel_pd(p,_mm256_castpd256_pd128(v));
  _mm_storel_pd(p+1,_mm256_extractf128_pd(v,1));
}
static inline void put_pair(double *a,double *b,__m256d v)
{
  const __m128d l=_mm256_castpd256_pd128(v),h=_mm256_extractf128_pd(v,1);
  _mm_storeu_pd(a,_mm_unpacklo_pd(l,h));_mm_storeu_pd(b,_mm_unpackhi_pd(l,h));
}

/* One step per iteration; the decisions of up to 64 steps form one word. */
#define STEPS(...) \
  for (i=0;i<n;) { \
    const size_t end=n-i<64?n:i+64,at=i/64; \
    const unsigned spare=(unsigned)(at*64+64-end); \
    uint64_t left=0,right=0; \
    for (;i<end;++i) { \
      __VA_ARGS__ \
      { \
        const unsigned m=(unsigned)_mm256_movemask_pd(r); \
        left=2*left+(m&1u);right=2*right+(m>>3); \
      } \
    } \
    w[2*at]=~left<<spare;w[2*at+1]=~right<<spare; \
  }

/* z[2*j+c]: coordinate j of channel c. f, g: feedback and resonator. */
#define RESONATOR(NAME,F,G) \
int NAME(double *z,double *peak,const double *x,const double *y,size_t n,uint64_t *w) \
{ \
  const __m256d q=OUTCOMES; \
  __m256d s0=BOTH(z),s1=BOTH(z+2),s2=BOTH(z+4),s3=BOTH(z+6), \
    s4=BOTH(z+8),s5=BOTH(z+10),s6=BOTH(z+12),s7=BOTH(z+14); \
  __m256d r=_mm256_setzero_pd(),ma=r,mb=r,mc=r,md=r,bad; \
  size_t i; \
  (void)peak; \
  STEPS( \
    const __m256d in=INPUT;const __m256i k=CTL(r); \
    __m256d v,t0,t2,t4,t6; \
    v=add(in,mul(ALL(F),s0)); \
    v=add(v,mul(ALL(F+1),s1)); \
    v=add(v,mul(ALL(F+2),s2)); \
    v=add(v,mul(ALL(F+3),s3)); \
    v=add(v,mul(ALL(F+4),s4)); \
    v=add(v,mul(ALL(F+5),s5)); \
    v=add(v,mul(ALL(F+6),s6)); \
    v=add(v,mul(ALL(F+7),s7)); \
    s0=PICK(s0,k); \
    PEAK(ma,s0,s1);PEAK(mb,s2,s3);PEAK(mc,s4,s5);PEAK(md,s6,s7); \
    t0=sub(add(sub(s0,mul(ALL(G),s1)),in),q); \
    t2=sub(add(s2,s1),mul(ALL(G+2),s3)); \
    t4=sub(add(s4,s3),mul(ALL(G+4),s5)); \
    t6=sub(add(s6,s5),mul(ALL(G+6),s7)); \
    s1=add(s1,s0);s3=add(s3,s2);s5=add(s5,s4);s7=add(s7,s6); \
    s0=t0;s2=t2;s4=t4;s6=t6; \
    r=PICK(v,k); \
  ) \
  s0=PICK(s0,CTL(r)); \
  put(z,s0);put(z+2,s1);put(z+4,s2);put(z+6,s3); \
  put(z+8,s4);put(z+10,s5);put(z+12,s6);put(z+14,s7); \
  bad=_mm256_cmp_pd(ma,_mm256_broadcast_pd((const __m128d *)(const void *)iq_cap),_CMP_NLE_UQ); \
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mb,_mm256_broadcast_pd((const __m128d *)(const void *)(iq_cap+2)),_CMP_NLE_UQ)); \
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mc,_mm256_broadcast_pd((const __m128d *)(const void *)(iq_cap+4)),_CMP_NLE_UQ)); \
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(md,_mm256_broadcast_pd((const __m128d *)(const void *)(iq_cap+6)),_CMP_NLE_UQ)); \
  return !_mm256_movemask_pd(bad); \
}

/* Feedback, resonator and ordinary-path bounds (recovery_entry_cap) of
 * resonator/dsd64 and resonator/dsd128, constants.h. */
static const double iq64_f[8]={0x1.8c6820552935cp-1, 0x1.2ae00ce47f38fp-2, 0x1.1bdc93065d3a2p-4, 0x1.6d3c1b9769298p-7,
  0x1.483288d391ea1p-10, 0x1.6043ea6119823p-14, 0x1.0117f9aaecde0p-18, -0x1.f8b57a3b60638p-25};
static const double iq64_g[8]={0x1.5410b4ecd8777p-14, 0., 0x1.5cd4894638d4bp-11, 0.,
  0x1.90b16b296efb0p-10, 0., 0x1.2306d378049d3p-9, 0.};
static const double iq128_f[8]={0x1.8b81ad93a3511p-1, 0x1.2d3cbb2ad41d0p-2, 0x1.253677ea92971p-4, 0x1.8bf2baeb919ecp-7,
  0x1.7bae9ebd4f5acp-10, 0x1.eb196cd976f47p-14, 0x1.9aa10e20cd36dp-18, 0x1.dea170d0cfd26p-24};
static const double iq128_g[8]={0x1.541278adea5b1p-16, 0., 0x1.5ce3651e600cfp-13, 0.,
  0x1.90d8a585387aap-12, 0., 0x1.23303a4db8f04p-11, 0.};
static const double iq_cap[8]={6.,16.,96.,768.,6144.,98304.,1572864.,25165824.};
RESONATOR(LANES_NAME(dsd64),iq64_f,iq64_g)
RESONATOR(LANES_NAME(dsd128),iq128_f,iq128_g)

/* R5: z[16..17] is the running balance. The coefficients are those of
 * dsd_sdm256.c, with the bounds of sdm256/fixed-gain.c. */
static const double r5[16]={
  -0x1.ffe4f936dcff4p+0, 0x1.ffc9f26db9fe8p-1, -0x1.142990d401d68p+0, 0x1.2b8dc3a02fc1bp-2,
  -0x1.ffedf827268d5p+0, 0x1.ffe4f9922ad2bp-1, -0x1.fa406237de2efp+0, 0x1.f8a4afa6a2e02p-1,
  -0x1.ffe8babbd3981p+0, 0x1.ffe4f9922ad2bp-1, -0x1.f1c5a156e3608p+0, 0x1.ec2e54e3fb4e8p-1,
  -0x1.ff9814abb5e18p+0, 0x1.ffe4f9922ad2bp-1, -0x1.c31a62bfcc50ep+0, 0x1.957bd94df6685p-1};
#define R5_ROW(e,o,j,a,b,c) \
  e=add(sub(mul(ALL(r5+4*(j)),a),mul(ALL(r5+4*(j)+2),b)),c); \
  o=sub(mul(ALL(r5+4*(j)+1),a),mul(ALL(r5+4*(j)+3),b));

int LANES_NAME(dsd256)(double *z,double *peak,const double *x,const double *y,size_t n,uint64_t *w)
{
  const __m256d q=OUTCOMES;
  __m256d s0=BOTH(z),s1=BOTH(z+2),s2=BOTH(z+4),s3=BOTH(z+6),
    s4=BOTH(z+8),s5=BOTH(z+10),s6=BOTH(z+12),s7=BOTH(z+14),balance=BOTH(z+16);
  __m256d r=_mm256_setzero_pd(),ma=r,mb=r,mc=r,md=r,mu=r,mbal=r,bad;
  __m256i k;
  size_t i;
  (void)peak;
  STEPS(
    const __m256d in=INPUT;
    __m256d u,d,t0,t1,t2,t3,v0,v1,v2,v3,o1,o3,o5,o7;
    k=CTL(r);
    /* The policy input associates to the left, the quantizer input to the right. */
    u=add(add(add(add(s0,s2),s4),s6),in);
    t2=add(s4,s6);t1=add(s2,t2);t0=add(s0,t1);
    t3=PICK(s6,k);t2=PICK(t2,k);t1=PICK(t1,k);t0=PICK(t0,k);
    o1=PICK(s1,k);o3=PICK(s3,k);o5=PICK(s5,k);o7=PICK(s7,k);
    r=PICK(u,k);
    PEAK(ma,PICK(s0,k),o1);PEAK(mb,PICK(s2,k),o3);PEAK(mc,PICK(s4,k),o5);PEAK(md,t3,o7);
    d=sub(q,in);
    v0=sub(d,t0);v1=sub(d,t1);v2=sub(d,t2);v3=sub(d,t3);
    R5_ROW(s0,s1,0,v0,v1,o1)
    R5_ROW(s2,s3,1,v1,v2,o3)
    R5_ROW(s4,s5,2,v2,v3,o5)
    R5_ROW(s6,s7,3,v3,d,o7)
    PEAK(mu,add(in,t0),r);
    balance=add(balance,PICK(d,CTL(r)));
    PEAK(mbal,balance,balance);
  )
  k=CTL(r);
  s0=PICK(s0,k);s1=PICK(s1,k);s2=PICK(s2,k);s3=PICK(s3,k);
  s4=PICK(s4,k);s5=PICK(s5,k);s6=PICK(s6,k);s7=PICK(s7,k);
  PEAK(ma,s0,s1);PEAK(mb,s2,s3);PEAK(mc,s4,s5);PEAK(md,s6,s7);
  put(z,s0);put(z+2,s1);put(z+4,s2);put(z+6,s3);
  put(z+8,s4);put(z+10,s5);put(z+12,s6);put(z+14,s7);put(z+16,balance);
  bad=_mm256_cmp_pd(_mm256_max_pd(_mm256_max_pd(ma,mb),_mm256_max_pd(mc,md)),_mm256_set1_pd(8.),_CMP_NLE_UQ);
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mu,_mm256_set1_pd(4.),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mbal,_mm256_set1_pd(6.),_CMP_NLE_UQ));
  return !_mm256_movemask_pd(bad);
}

/* Tree sum: z[16..17] is the previous output (+1 or -1). peak is laid out as
 * z, with the largest quantizer input at 16..17, and is updated. The
 * coefficients are those of dsd_sdm1024.c, the bounds those of
 * sdm1024/native.h. */
static const double tree_a[8]={0x1.08968dfee69acp+0, 0x1.aa257f1817954p-2, 0x1.85caca10b4f56p-4, 0x1.03a2f5e006c44p-6,
  0x1.db394203746cdp-10, 0x1.56cca6b79cb80p-13, 0x1.27025f6877d3ep-17, 0x1.b5c1ad6c64fcfp-22};
static const double tree_g[8]={0x1.4b0f69135a8b8p-22, 0., 0x1.4a32682450008p-19, 0., 0x1.6de316d301b7fp-18, 0., 0x1.f15a41d9fc7d1p-18, 0.};
#define TREE_BIAS (-0x1.47ae147ae147bp-4)
int LANES_NAME(dsd1024)(double *z,double *peak,const double *x,const double *y,size_t n,uint64_t *w)
{
  static const double cap[8]={0x1p10,0x1p12,0x1p15,0x1p18,0x1p21,0x1p24,0x1p27,0x1p30};
  const __m256d q=OUTCOMES,bias=_mm256_setr_pd(TREE_BIAS,-TREE_BIAS,TREE_BIAS,-TREE_BIAS);
  __m256d s0=BOTH(z),s1=BOTH(z+2),s2=BOTH(z+4),s3=BOTH(z+6),
    s4=BOTH(z+8),s5=BOTH(z+10),s6=BOTH(z+12),s7=BOTH(z+14);
  __m256d r=BOTH(z+16),ma=PAIR(peak,peak+2),mb=PAIR(peak+4,peak+6),
    mc=PAIR(peak+8,peak+10),md=PAIR(peak+12,peak+14),mv=BOTH(peak+16),bad;
  size_t i;
  STEPS(
    const __m256d in=INPUT;const __m256i k=CTL(r);
    __m256d v,p0,p1,p2,p3,t0,t2,t4,t6;
    p0=add(mul(ALL(tree_a),s0),mul(ALL(tree_a+1),s1));
    p1=add(mul(ALL(tree_a+2),s2),mul(ALL(tree_a+3),s3));
    p2=add(mul(ALL(tree_a+4),s4),mul(ALL(tree_a+5),s5));
    p3=add(mul(ALL(tree_a+6),s6),mul(ALL(tree_a+7),s7));
    v=add(add(add(in,add(p0,p1)),add(p2,p3)),bias);
    s0=PICK(s0,k);
    t0=sub(add(sub(s0,mul(ALL(tree_g),s1)),in),q);
    t2=sub(add(s2,s1),mul(ALL(tree_g+2),s3));
    t4=sub(add(s4,s3),mul(ALL(tree_g+4),s5));
    t6=sub(add(s6,s5),mul(ALL(tree_g+6),s7));
    s1=add(s1,s0);s3=add(s3,s2);s5=add(s5,s4);s7=add(s7,s6);
    /* s0 is one step behind the others here: its last step is added below. */
    PEAK(ma,s0,s1);PEAK(mb,t2,s3);PEAK(mc,t4,s5);PEAK(md,t6,s7);
    s0=t0;s2=t2;s4=t4;s6=t6;
    r=PICK(v,k);
    PEAK(mv,r,r);
  )
  s0=PICK(s0,CTL(r));
  PEAK(ma,s0,s1);
  put(z,s0);put(z+2,s1);put(z+4,s2);put(z+6,s3);
  put(z+8,s4);put(z+10,s5);put(z+12,s6);put(z+14,s7);
  put(z+16,_mm256_or_pd(_mm256_and_pd(r,_mm256_set1_pd(-0.)),_mm256_set1_pd(1.)));
  put_pair(peak,peak+2,ma);put_pair(peak+4,peak+6,mb);
  put_pair(peak+8,peak+10,mc);put_pair(peak+12,peak+14,md);put(peak+16,mv);
  bad=_mm256_cmp_pd(ma,_mm256_broadcast_pd((const __m128d *)(const void *)cap),_CMP_NLE_UQ);
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mb,_mm256_broadcast_pd((const __m128d *)(const void *)(cap+2)),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mc,_mm256_broadcast_pd((const __m128d *)(const void *)(cap+4)),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(md,_mm256_broadcast_pd((const __m128d *)(const void *)(cap+6)),_CMP_NLE_UQ));
  bad=_mm256_or_pd(bad,_mm256_cmp_pd(mv,_mm256_set1_pd(8.),_CMP_NLE_UQ));
  return !_mm256_movemask_pd(bad);
}
