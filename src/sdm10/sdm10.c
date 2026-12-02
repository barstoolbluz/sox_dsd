/* R9-PERF R3: certified first-bit dominance; exact R2 fallback. */
#include "sdm10.h"
#include <float.h>
#include <limits.h>
#include <fenv.h>
#include <math.h>
#include <string.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif
#if defined(__FAST_MATH__) || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || FLT_EVAL_METHOD != 0 || CHAR_BIT != 8
#error Unsupported arithmetic
#endif
_Static_assert(sizeof(double)==8,"binary64 storage");
#define N 10
#define MAGIC UINT64_C(0x53444d3130523301)
typedef struct {const char *id;uint8_t identity[32];double d[N],c[N],k[N],a[N],cap[N];int anchored;int horizon;double linear[10][N+1],cost[1024],row_min[32];} table;
#include "core_tables.h"
#define TABLE_COUNT (sizeof(tables)/sizeof(tables[0]))
static int environment(void){
    if(fegetround()!=FE_TONEAREST)return 0;
#if defined(__SSE2__)
    if((_mm_getcsr() & 0xe040u)!=0 || (_mm_getcsr() & 0x1f80u)!=0x1f80u)return 0;
#endif
    /* Volatile arithmetic probes cover gradual underflow and denormal input
       handling on non-SSE targets as well. An unsupported FP environment
       must be rejected; traps must be masked by the caller. */
    volatile double normal=DBL_MIN, half=0.5, tiny=0x1p-1074;
    if(normal*half!=0x1p-1023 || tiny+tiny!=0x1p-1073)return 0;
    return 1;
}
static int overlaps(const void *a,size_t na,const void *b,size_t nb){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;if(!na||!nb)return 0;
    if(na>UINTPTR_MAX-x||nb>UINTPTR_MAX-y)return 1;
    return x<y+nb&&y<x+na;
}
static int valid(const sdm10_state *st){
    if(!st||st->magic!=MAGIC||st->table_index>=TABLE_COUNT||st->interventions>st->samples)return 0;
    const table *p=tables+st->table_index;const double *s=st->s;
    for(unsigned i=0;i<N;i++)if(!isfinite(s[i])||fabs(s[i])>p->cap[i]*(1.+0x1p-50))return 0;
    unsigned j=0;
    if(p->anchored){if(fabs(s[0])>p->cap[0]||fabs(s[1])>p->cap[1])return 0;j=2;}
    for(;j<N;j+=2){double e=s[j]*s[j];e=e+s[j+1]*s[j+1];if(!(e<=p->cap[j]*p->cap[j]))return 0;}
    return 1;
}
/* Affine path scoring for constant-input receding-horizon quadratic cost.
 * The common quadratic term in the input/state is removed algebraically.
 * Score arithmetic: (path_constant + low_sign_sum) + high_sign_sum.
 * First-bit ties prefer the greedy sign of v; no other tie affects state. */
static inline void sign_sums(double *out,const double *h,int n){
    double tmp[32];out[0]=0.;int count=1;
    for(int j=0;j<n;j++){
        for(int i=0;i<count;i++){tmp[2*i]=out[i]-h[j];tmp[2*i+1]=out[i]+h[j];}
        count*=2;for(int i=0;i<count;i++)out[i]=tmp[i];
    }
}
static inline void prepare(const table *p,const double *s,double x,double *lo,double *hi){
    double h[10];for(int i=0;i<p->horizon;i++){
        double v=p->linear[i][N]*x;
        for(int j=0;j<N;j++)v=v+p->linear[i][j]*s[j];
        h[i]=v;
    }
    int nlo=(p->horizon+1)/2,nhi=p->horizon-nlo;
    sign_sums(lo,h+nhi,nlo);sign_sums(hi,h,nhi);
}
static inline int decision(double negative,double positive,double v){
    if(negative<positive)return -1;
    if(positive<negative)return 1;
    return signbit(v)?-1:1;
}
/* Exact lower bound: min_j(c_j) + min_j(lo_j) <= c_j + lo_j.
 * Rounded binary64 addition is monotone on finite operands; the same
 * second addition by hi preserves the inequality. Skips ties only within
 * a first-bit group, never across first-bit groups. No new state. */
static inline int prediction(const table *p,double v,const double *s,double x){
    double lo[32],hi[32];prepare(p,s,x,lo,hi);
    int nl=1<<((p->horizon+1)/2),nh=(1<<p->horizon)/nl;
    double best[2]={DBL_MAX,DBL_MAX},lm=lo[0];
    for(int j=1;j<nl;j++)if(lo[j]<lm)lm=lo[j];
    for(int i=0;i<nh;i++){
        int k=i>=nh/2;
        if((p->row_min[i]+lm)+hi[i]>=best[k])continue;
        for(int j=0;j<nl;j++){
            double score=(p->cost[i*nl+j]+lo[j])+hi[i];
            if(score<best[k])best[k]=score;
        }
    }
    return decision(best[0],best[1],v);
}
/* Exact same operation order as the native screen. */
static inline int step(const table *p,double s[N],double x,uint64_t *forced){
    double v=x,t[N];
    for(int i=0;i<N;i++)v=v+p->a[i]*s[i];
    int q=prediction(p,v,s,x);
    if(p->anchored && fabs(s[0])>6.) {
        int safe=signbit(s[0])?-1:1;
        *forced+=(safe!=q); q=safe;
    }
    t[0]=p->d[0]*s[0]-p->k[0]*s[1];
    t[0]=t[0]+x; t[0]=t[0]-(double)q;
    for(int i=1;i<N-1;i++) {
        double b=p->d[i]*s[i]+p->c[i]*s[i-1];
        t[i]=b-p->k[i]*s[i+1];
    }
    t[N-1]=p->d[N-1]*s[N-1]+p->c[N-1]*s[N-2];
    memcpy(s,t,sizeof(t));return q;
}
/* Keep all ten state coordinates local to the block.  The public entry
 * point has already rejected aliasing and invalid input; each update uses
 * the old state, and the quantizer is the same left-associated sum.
 * Deliberately retain multiplications by zero and all signed-zero behavior. */
static void block_scalar(const table *p, double *restrict state, const double *restrict in, int8_t *restrict out, size_t n, uint64_t *restrict forced) {
    double s0=state[0], s1=state[1], s2=state[2], s3=state[3], s4=state[4], s5=state[5], s6=state[6], s7=state[7], s8=state[8], s9=state[9];
    uint64_t f=*forced;
    for(size_t j=0;j<n;j++){
        double x=in[j],v=x;
        v=v+p->a[0]*s0;
        v=v+p->a[1]*s1;
        v=v+p->a[2]*s2;
        v=v+p->a[3]*s3;
        v=v+p->a[4]*s4;
        v=v+p->a[5]*s5;
        v=v+p->a[6]*s6;
        v=v+p->a[7]*s7;
        v=v+p->a[8]*s8;
        v=v+p->a[9]*s9;
        double ss[N]={s0,s1,s2,s3,s4,s5,s6,s7,s8,s9};int q=prediction(p,v,ss,x);
        if(p->anchored && fabs(s0)>6.){int safe=signbit(s0)?-1:1; f+=(safe!=q);q=safe;}
        double t0=p->d[0]*s0-p->k[0]*s1; t0=t0+x;t0=t0-(double)q;
        double t1=p->d[1]*s1+p->c[1]*s0;t1=t1-p->k[1]*s2;
        double t2=p->d[2]*s2+p->c[2]*s1;t2=t2-p->k[2]*s3;
        double t3=p->d[3]*s3+p->c[3]*s2;t3=t3-p->k[3]*s4;
        double t4=p->d[4]*s4+p->c[4]*s3;t4=t4-p->k[4]*s5;
        double t5=p->d[5]*s5+p->c[5]*s4;t5=t5-p->k[5]*s6;
        double t6=p->d[6]*s6+p->c[6]*s5;t6=t6-p->k[6]*s7;
        double t7=p->d[7]*s7+p->c[7]*s6;t7=t7-p->k[7]*s8;
        double t8=p->d[8]*s8+p->c[8]*s7;t8=t8-p->k[8]*s9;
        double t9=p->d[9]*s9+p->c[9]*s8;
        out[j]=(int8_t)q;
        s0=t0;s1=t1;s2=t2;s3=t3;s4=t4;s5=t5;s6=t6;s7=t7;s8=t8;s9=t9;
    }
    state[0]=s0;state[1]=s1;state[2]=s2;state[3]=s3;state[4]=s4;state[5]=s5;state[6]=s6;state[7]=s7;state[8]=s8;state[9]=s9;
    *forced=f;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
#include <immintrin.h>
/* Same finite scores and min ordering as the scalar kernel; no FMA. */
__attribute__((target("avx2")))
static inline int prediction_avx2(const table *p,double v,const double *s,double x){
    double lo[32],hi[32];prepare(p,s,x,lo,hi);
    int nl=1<<((p->horizon+1)/2),nh=(1<<p->horizon)/nl;
    double best[2],lm=lo[0];
    for(int j=1;j<nl;j++)if(lo[j]<lm)lm=lo[j];
    for(int k=0;k<2;k++){
        double b=DBL_MAX;
        for(int i=k*(nh/2);i<(k+1)*(nh/2);i++){
            if((p->row_min[i]+lm)+hi[i]>=b)continue;
            __m256d minimum=_mm256_set1_pd(DBL_MAX),h=_mm256_set1_pd(hi[i]);
            for(int j=0;j<nl;j+=4){
                __m256d score=_mm256_add_pd(_mm256_add_pd(_mm256_loadu_pd(p->cost+i*nl+j),_mm256_loadu_pd(lo+j)),h);
                minimum=_mm256_min_pd(minimum,score);
            }
            double lanes[4];_mm256_storeu_pd(lanes,minimum);
            for(int j=0;j<4;j++)if(lanes[j]<b)b=lanes[j];
        }
        best[k]=b;
    }
    return decision(best[0],best[1],v);
}
/* Even lanes are s2,s4,s6,s8; odd lanes are s3,s5,s7,s9.
 * The independent state updates and products are vectorized, not the
 * dependent quantizer reduction.  Never use a horizontal sum or FMA here.
 * s0 and s1 remain scalar; the last odd lane has no k term, so preserve
 * its pre-subtraction value, including its sign of zero.  The other
 * zero-coefficient terms must still be evaluated.  Dispatch is per block. */
__attribute__((target("avx2")))
static void block_avx2(const table *p, double *restrict state, const double *restrict in, int8_t *restrict out, size_t n, uint64_t *restrict forced) {
    const __m256d de=_mm256_setr_pd(p->d[2],p->d[4],p->d[6],p->d[8]);
    const __m256d do_=_mm256_setr_pd(p->d[3],p->d[5],p->d[7],p->d[9]);
    const __m256d ce=_mm256_setr_pd(p->c[2],p->c[4],p->c[6],p->c[8]);
    const __m256d co=_mm256_setr_pd(p->c[3],p->c[5],p->c[7],p->c[9]);
    const __m256d ke=_mm256_setr_pd(p->k[2],p->k[4],p->k[6],p->k[8]);
    const __m256d ko=_mm256_setr_pd(p->k[3],p->k[5],p->k[7],0.);
    const __m256d ae=_mm256_setr_pd(p->a[2],p->a[4],p->a[6],p->a[8]);
    const __m256d ao=_mm256_setr_pd(p->a[3],p->a[5],p->a[7],p->a[9]);
    __m256d e=_mm256_setr_pd(state[2],state[4],state[6],state[8]);
    __m256d o=_mm256_setr_pd(state[3],state[5],state[7],state[9]);
    double s0=state[0],s1=state[1];uint64_t f=*forced;
    for(size_t j=0;j<n;j++){
        double x=in[j],v=x;
        const __m256d pe=_mm256_mul_pd(ae,e),po=_mm256_mul_pd(ao,o);
        double ve[4],vo[4];_mm256_storeu_pd(ve,pe);_mm256_storeu_pd(vo,po);
        v=v+p->a[0]*s0;v=v+p->a[1]*s1;
        for(int i=0;i<4;i++){v=v+ve[i];v=v+vo[i];}
        double ss[N]={s0,s1};
        double xe[4],xo[4];_mm256_storeu_pd(xe,e);_mm256_storeu_pd(xo,o);for(int i=0;i<4;i++){ss[2+2*i]=xe[i];ss[3+2*i]=xo[i];}
        int q=prediction_avx2(p,v,ss,x);
        if(p->anchored && fabs(s0)>6.){int safe=signbit(s0)?-1:1; f+=(safe!=q);q=safe;}
        double t0=p->d[0]*s0-p->k[0]*s1;t0=t0+x;t0=t0-(double)q;
        double t1=p->d[1]*s1+p->c[1]*s0;t1=t1-p->k[1]*_mm_cvtsd_f64(_mm256_castpd256_pd128(e));
        __m256d prev=_mm256_blend_pd(_mm256_permute4x64_pd(o,_MM_SHUFFLE(2,1,0,0)),_mm256_set1_pd(s1),1);
        __m256d next=_mm256_permute4x64_pd(e,_MM_SHUFFLE(3,3,2,1));
        __m256d en=_mm256_sub_pd(_mm256_add_pd(_mm256_mul_pd(de,e),_mm256_mul_pd(ce,prev)),_mm256_mul_pd(ke,o));
        __m256d ob=_mm256_add_pd(_mm256_mul_pd(do_,o),_mm256_mul_pd(co,e));
        o=_mm256_blend_pd(_mm256_sub_pd(ob,_mm256_mul_pd(ko,next)),ob,8);
        e=en;s0=t0;s1=t1;out[j]=(int8_t)q;
    }
    double ee[4],oo[4];_mm256_storeu_pd(ee,e);_mm256_storeu_pd(oo,o);
    state[0]=s0;state[1]=s1;for(int i=0;i<4;i++){state[2+2*i]=ee[i];state[3+2*i]=oo[i];}*forced=f;
}
#endif


#include "h8_tables.h"
#include "central4567.h"
#include "dominance3.h"
/* A strictly dominating first-bit group certifies the decision.  All
 * eight projections must be bounded; otherwise the ordinary R2 search runs.
 * For |h| <= 2^40, the conservative absolute error budget for the two
 * reference scores and computed high-half difference is < 1/16.  Each
 * threshold is an upward-rounded exact maximum cost difference + 1/16.
 * Compare strictly: ties and uncertified cases fall back. See REPORT.md. */
static inline int dominance_scalar(const double h[8]) {
    double a=fabs(h[0]);
    if(!(a>128.))return 0;
    for(int i=0;i<8;i++)if(!(fabs(h[i])<=0x1p40))return 0;
    int q=signbit(h[0])?1:-1;
    /* Pair paths with identical seven-bit suffixes. */
    if(a>362.)return q;
    /* Match every opposing row to row 3 (or mirror row 12), same column.
     * Differences are 2*h0 + {0,2*h1} + {-2*h2,0} + {-2*h3,0},
     * after normalizing high-half signs to h0 >= 0. */
    double sg=q==1?-2.:2.,b=sg*h[1],c=-sg*h[2],d=-sg*h[3];
    a=2.*a;
    double z[4]={(c+d)+a,c+a,d+a,a};
    for(int k=0;k<4;k++)if(!(z[k]>h8_dom3[k]))return 0;
    for(int k=0;k<4;k++)if(!(z[k]+b>h8_dom3[k+4]))return 0;
    return q;
}

/* Fixed H8: independent projection rows, left-associated reference sums. */
static inline void sums4(double *out,const double *h){
    /* For opposite paths RN(-z) = -RN(z) except the sign of an exact
     * zero. Score comparison ignores zero sign, and finite additions
     * cannot turn a zero-sign difference into a numeric difference. */
    double a=0.-h[0];
    double t[2]={a-h[1],a+h[1]};
    for(int j=0;j<2;j++){
        double u=t[j]-h[2],v=t[j]+h[2];
        out[4*j]=u-h[3];out[4*j+1]=u+h[3];
        out[4*j+2]=v-h[3];out[4*j+3]=v+h[3];
    }
    for(int j=0;j<8;j++)out[15-j]=-out[j];
}
/* Minimum after adding a common finite number equals the rounded sum of
 * the minimum and that number. Ties within each first-bit group are immaterial. */
static inline int h8_scalar(const table *p,const double l[11][8],const double *s,double x) {
    double h[8],lo[16],hi[16];
    for(int i=0;i<8;i++)h[i]=l[10][i]*x;
    for(int j=0;j<10;j++)for(int i=0;i<8;i++)h[i]=h[i]+l[j][i]*s[j];
    int certified=dominance_scalar(h);if(certified)return certified;
    sums4(lo,h+4);sums4(hi,h);
    /* Same exact bounds as SIMD, using the frozen central/omitted order. */
    double best[2]={DBL_MAX,DBL_MAX}, m[2][4];
    for(int i=0;i<4;i++){m[0][i]=h8_central[0][i]+lo[0];m[1][i]=h8_central[0][i]+lo[15];}
    for(int j=1;j<16;j++)for(int i=0;i<4;i++){
        double a=h8_central[j][i]+lo[j],b=h8_central[j][i]+lo[15-j];
        if(a<m[0][i])m[0][i]=a;
        if(b<m[1][i])m[1][i]=b;
    }
    for(int i=0;i<4;i++){double a=m[0][i]+hi[i+4],b=m[1][i]+hi[11-i];if(a<best[0])best[0]=a;if(b<best[1])best[1]=b;}
    double lm=0.;for(int i=4;i<8;i++)lm=lm-fabs(h[i]);
    double lb[2]={DBL_MAX,DBL_MAX};
    for(int i=0;i<4;i++){
        double t=h8_omitted_min[i]+lm,a=t+hi[i],b=t+hi[15-i];if(a<lb[0])lb[0]=a;if(b<lb[1])lb[1]=b;
    }
    if(best[0]<best[1] && best[0]<lb[1])return -1;
    if(best[1]<best[0] && best[1]<lb[0])return 1;
    for(int k=0;k<2;k++)if(lb[k]<best[k]){
        for(int i=0;i<4;i++){
            double m=DBL_MAX;
            for(int j=0;j<16;j++){double v=h8_central[j][i+4]+lo[k?15-j:j];if(v<m)m=v;}
            double v=m+hi[k?15-i:i];if(v<best[k])best[k]=v;
        }
    }
    if(best[0]<best[1])return -1;
    if(best[1]<best[0])return 1;
    double v=x;for(int j=0;j<10;j++)v=v+p->a[j]*s[j];
    return signbit(v)?-1:1;
}
static void h8_portable(const table *p,double *restrict s,const double *restrict in,int8_t *restrict out,size_t n,uint64_t *restrict forced){
    const double (*l)[8]=h8_linear;
    uint64_t f=*forced;
    for(size_t j=0;j<n;j++){
        double x=in[j];int q=h8_scalar(p,l,s,x);
        if(fabs(s[0])>6.){int safe=signbit(s[0])?-1:1;f+=(safe!=q);q=safe;}
        double t[10];t[0]=p->d[0]*s[0]-p->k[0]*s[1];t[0]=t[0]+x;t[0]=t[0]-(double)q;
        for(int i=1;i<9;i++){double b=p->d[i]*s[i]+p->c[i]*s[i-1];t[i]=b-p->k[i]*s[i+1];}
        t[9]=p->d[9]*s[9]+p->c[9]*s[8];memcpy(s,t,sizeof(t));out[j]=(int8_t)q;
    }
    *forced=f;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
__attribute__((target("avx")))
static inline double hmin4(__m256d v){
    __m128d z=_mm_min_pd(_mm256_castpd256_pd128(v),_mm256_extractf128_pd(v,1));z=_mm_min_sd(z,_mm_unpackhi_pd(z,z));return _mm_cvtsd_f64(z);
}
__attribute__((target("avx2")))
static inline int dominance_avx2(const double h[8],__m256d h0,__m256d h1){
    int q=0;
        if(fabs(h[0])>128){
            const __m256d sign=_mm256_set1_pd(-0.);
            __m256d a0=_mm256_andnot_pd(sign,h0),a1=_mm256_andnot_pd(sign,h1);
            if(_mm256_movemask_pd(_mm256_cmp_pd(a0,_mm256_set1_pd(0x1p40),_CMP_LE_OQ))==15 &&
               _mm256_movemask_pd(_mm256_cmp_pd(a1,_mm256_set1_pd(0x1p40),_CMP_LE_OQ))==15){
                if(fabs(h[0])>362.)q=signbit(h[0])?1:-1;
                else {
                    double a=2.*fabs(h[0]),sg=signbit(h[0])?-2.:2.;
                    double b=sg*h[1],c=-sg*h[2],d=-sg*h[3];
                    __m256d z=_mm256_add_pd(_mm256_setr_pd(c,c,0.,0.),_mm256_setr_pd(d,0.,d,0.));
                    z=_mm256_add_pd(z,_mm256_set1_pd(a));
                    __m256d z1=_mm256_add_pd(z,_mm256_set1_pd(b));
                    if(_mm256_movemask_pd(_mm256_cmp_pd(z,_mm256_load_pd(h8_dom3),_CMP_GT_OQ))==15 &&
                       _mm256_movemask_pd(_mm256_cmp_pd(z1,_mm256_load_pd(h8_dom3+4),_CMP_GT_OQ))==15)q=signbit(h[0])?1:-1;
                }
            }
        }
    return q;
}

__attribute__((target("avx2")))
static void h8_avx2(const table *p,double *restrict s,const double *restrict in,int8_t *restrict out,size_t n,uint64_t *restrict forced){
    const double (*l)[8]=h8_linear;
    uint64_t f=*forced;
    for(size_t j=0;j<n;j++){
        double x=in[j],h[8],lo[16],hi[16];
        __m256d h0=_mm256_mul_pd(_mm256_loadu_pd(l[10]+0),_mm256_set1_pd(x));
        __m256d h1=_mm256_mul_pd(_mm256_loadu_pd(l[10]+4),_mm256_set1_pd(x));
        for(int k=0;k<10;k++){
            h0=_mm256_add_pd(h0,_mm256_mul_pd(_mm256_loadu_pd(l[k]+0),_mm256_set1_pd(s[k])));
            h1=_mm256_add_pd(h1,_mm256_mul_pd(_mm256_loadu_pd(l[k]+4),_mm256_set1_pd(s[k])));
        }
        _mm256_storeu_pd(h+0,h0);
        _mm256_storeu_pd(h+4,h1);
        int q=dominance_avx2(h,h0,h1);
        if(!q){
        sums4(lo,h+4);sums4(hi,h);
        const __m256d l0=_mm256_load_pd(h8_central[0]);
        __m256d m0=_mm256_add_pd(l0,_mm256_set1_pd(lo[0]));
        __m256d m1=_mm256_add_pd(l0,_mm256_set1_pd(lo[15]));
        for(int k=1;k<16;k++){
            __m256d c=_mm256_load_pd(h8_central[k]);
            m0=_mm256_min_pd(m0,_mm256_add_pd(c,_mm256_set1_pd(lo[k])));
            m1=_mm256_min_pd(m1,_mm256_add_pd(c,_mm256_set1_pd(lo[15-k])));
        }
        __m256d h0c=_mm256_setr_pd(hi[4],hi[5],hi[6],hi[7]);
        __m256d h1c=_mm256_setr_pd(hi[11],hi[10],hi[9],hi[8]);
        __m256d h0o=_mm256_setr_pd(hi[0],hi[1],hi[2],hi[3]);
        __m256d h1o=_mm256_setr_pd(hi[15],hi[14],hi[13],hi[12]);
        double b0=hmin4(_mm256_add_pd(m0,h0c)),b1=hmin4(_mm256_add_pd(m1,h1c));
        /* Exact numerical minimum of the low sign-sums: greedily select
         * -abs(h[k]) at each step. RN addition is monotone. A sign-of-zero
         * difference is irrelevant to numerical comparison. Each omitted
         * row bound uses the reference two rounded additions. */
        double lm=0.;for(int k=4;k<8;k++)lm=lm-fabs(h[k]);
        __m256d lb=_mm256_add_pd(_mm256_load_pd(h8_omitted_min),_mm256_set1_pd(lm));
        double lb0=hmin4(_mm256_add_pd(lb,h0o)),lb1=hmin4(_mm256_add_pd(lb,h1o));
        /* Strict comparisons certify the winning first bit even if that
         * group's omitted paths could improve its minimum. Ties fall back. */
        if(b0<b1 && b0<lb1)q=-1;
        else if(b1<b0 && b1<lb0)q=1;
        else {
            __m256d n0=_mm256_set1_pd(DBL_MAX),n1=n0;
            for(int k=0;k<16;k++){
                __m256d c=_mm256_load_pd(h8_central[k]+4);
                n0=_mm256_min_pd(n0,_mm256_add_pd(c,_mm256_set1_pd(lo[k])));
                n1=_mm256_min_pd(n1,_mm256_add_pd(c,_mm256_set1_pd(lo[15-k])));
            }
            double t0=hmin4(_mm256_add_pd(n0,h0o)),t1=hmin4(_mm256_add_pd(n1,h1o));
            if(t0<b0)b0=t0;
            if(t1<b1)b1=t1;
            if(b0<b1)q=-1;else if(b1<b0)q=1;else {double v=x;for(int k=0;k<10;k++)v=v+p->a[k]*s[k];q=signbit(v)?-1:1;}
        }
        }
        if(fabs(s[0])>6.){int safe=signbit(s[0])?-1:1;f+=(safe!=q);q=safe;}
        double t[10];t[0]=p->d[0]*s[0]-p->k[0]*s[1];t[0]=t[0]+x;t[0]=t[0]-(double)q;
        for(int i=1;i<9;i++){double b=p->d[i]*s[i]+p->c[i]*s[i-1];t[i]=b-p->k[i]*s[i+1];}
        t[9]=p->d[9]*s[9]+p->c[9]*s[8];memcpy(s,t,sizeof(t));out[j]=(int8_t)q;
    }
    *forced=f;
}
#endif

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
#if defined(SDM10_PREFER_AVX512) && !defined(SDM10_DISABLE_AVX512)
__attribute__((target("avx512f")))
static void h8_avx512f(const table *p,double *restrict s,const double *restrict in,int8_t *restrict out,size_t n,uint64_t *restrict forced){
    const double (*l)[8]=h8_linear;
    uint64_t f=*forced;
    for(size_t j=0;j<n;j++){
        double x=in[j],h[8],lo[16],hi[16];
        __m512d h0=_mm512_mul_pd(_mm512_loadu_pd(l[10]+0),_mm512_set1_pd(x));
        for(int k=0;k<10;k++){
            h0=_mm512_add_pd(h0,_mm512_mul_pd(_mm512_loadu_pd(l[k]+0),_mm512_set1_pd(s[k])));
        }
        _mm512_storeu_pd(h+0,h0);
        int q=dominance_scalar(h);
        if(!q){
        sums4(lo,h+4);sums4(hi,h);
        __m512i flip=_mm512_setr_epi64(0,0,0,0,INT64_MIN,INT64_MIN,INT64_MIN,INT64_MIN);
        __m512d m=_mm512_set1_pd(DBL_MAX);
        for(int k=0;k<16;k++){
            __m512d l0=_mm512_set1_pd(lo[k]);
            l0=_mm512_castsi512_pd(_mm512_xor_si512(_mm512_castpd_si512(l0),flip));
            __m512d c=_mm512_broadcast_f64x4(_mm256_load_pd(h8_central[k]));
            m=_mm512_min_pd(m,_mm512_add_pd(c,l0));
        }
        __m512d hc=_mm512_setr_pd(hi[4],hi[5],hi[6],hi[7],hi[11],hi[10],hi[9],hi[8]);
        m=_mm512_add_pd(m,hc);
        double b0=hmin4(_mm512_castpd512_pd256(m)),b1=hmin4(_mm512_extractf64x4_pd(m,1));
        /* Exact numerical minimum of the low sign-sums: greedily select
         * -abs(h[k]) at each step. RN addition is monotone. A sign-of-zero
         * difference is irrelevant to numerical comparison. Each omitted
         * row bound uses the reference two rounded additions. */
        double lm=0.;for(int k=4;k<8;k++)lm=lm-fabs(h[k]);
        __m512d ho=_mm512_setr_pd(hi[0],hi[1],hi[2],hi[3],hi[15],hi[14],hi[13],hi[12]);
        __m512d lb=_mm512_add_pd(_mm512_add_pd(_mm512_broadcast_f64x4(_mm256_load_pd(h8_omitted_min)),_mm512_set1_pd(lm)),ho);
        double lb0=hmin4(_mm512_castpd512_pd256(lb)),lb1=hmin4(_mm512_extractf64x4_pd(lb,1));
        /* Strict comparisons certify the winning first bit even if that
         * group's omitted paths could improve its minimum. Ties fall back. */
        if(b0<b1 && b0<lb1)q=-1;
        else if(b1<b0 && b1<lb0)q=1;
        else {
            m=_mm512_set1_pd(DBL_MAX);
            for(int k=0;k<16;k++){
                __m512d l0=_mm512_set1_pd(lo[k]);
                l0=_mm512_castsi512_pd(_mm512_xor_si512(_mm512_castpd_si512(l0),flip));
                __m512d c=_mm512_broadcast_f64x4(_mm256_load_pd(h8_central[k]+4));
                m=_mm512_min_pd(m,_mm512_add_pd(c,l0));
            }
            m=_mm512_add_pd(m,ho);
            double t0=hmin4(_mm512_castpd512_pd256(m)),t1=hmin4(_mm512_extractf64x4_pd(m,1));
            if(t0<b0)b0=t0;
            if(t1<b1)b1=t1;
            if(b0<b1)q=-1;else if(b1<b0)q=1;else {double v=x;for(int k=0;k<10;k++)v=v+p->a[k]*s[k];q=signbit(v)?-1:1;}
        }
        }
        if(fabs(s[0])>6.){int safe=signbit(s[0])?-1:1;f+=(safe!=q);q=safe;}
        double t[10];t[0]=p->d[0]*s[0]-p->k[0]*s[1];t[0]=t[0]+x;t[0]=t[0]-(double)q;
        for(int i=1;i<9;i++){double b=p->d[i]*s[i]+p->c[i]*s[i-1];t[i]=b-p->k[i]*s[i+1];}
        t[9]=p->d[9]*s[9]+p->c[9]*s[8];memcpy(s,t,sizeof(t));out[j]=(int8_t)q;
    }
    *forced=f;
}
#endif
#endif

#ifdef SDM10_TEST_TABLES
int sdm10_test_dominance_scalar(const double h[8]){return dominance_scalar(h);}
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
__attribute__((target("avx2")))
static int test_dom_avx2_impl(const double h[8]){return dominance_avx2(h,_mm256_loadu_pd(h),_mm256_loadu_pd(h+4));}
#endif
int sdm10_test_dominance_avx2(const double h[8]){
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
    if(__builtin_cpu_supports("avx2"))return test_dom_avx2_impl(h);
#endif
    (void)h;return 0;
}
const char *sdm10_perf_kernel(void){
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
#if defined(SDM10_PREFER_AVX512) && !defined(SDM10_DISABLE_AVX512)
    if(__builtin_cpu_supports("avx512f"))return "avx512f";
#endif
    if(__builtin_cpu_supports("avx2"))return "avx2";
#endif
    return "portable";
}
int sdm10_verify_h8_layout(void){
    if(TABLE_COUNT!=4 || strcmp(tables[3].id,"1b9154348dda83760c843df7a904b64f4b2f2c2a34e27343d88574f879da9641") || !tables[3].anchored || tables[3].horizon!=8)return 0;
    for(int j=0;j<11;j++)for(int i=0;i<8;i++)if(memcmp(&h8_linear[j][i],&tables[3].linear[i][j],8))return 0;
    for(int j=0;j<16;j++)for(int i=0;i<16;i++)if(memcmp(&h8_cost[j][i],&tables[3].cost[16*i+j],8))return 0;
    for(int j=0;j<256;j++)if(memcmp(&tables[3].cost[j],&tables[3].cost[255-j],8))return 0;
    for(int j=0;j<16;j++)for(int i=0;i<8;i++)if(memcmp(&h8_central[j][i],&h8_cost[j][(i+4)%8],8))return 0;
    for(int i=0;i<4;i++){
        double m=h8_cost[0][i];for(int j=1;j<16;j++)if(h8_cost[j][i]<m)m=h8_cost[j][i];
        if(memcmp(&m,&h8_omitted_min[i],8))return 0;
    }
    return 1;
}
#endif
const char *sdm10_id(unsigned index){return index<TABLE_COUNT?tables[index].id:NULL;}
int sdm10_init(sdm10_state *st,unsigned index){
    if(!st||index>=TABLE_COUNT)return SDM10_ARGUMENT;
    if(!environment())return SDM10_ENV;
    memset(st,0,sizeof(*st));st->magic=MAGIC;st->table_index=index;return SDM10_OK;
}
int sdm10_process(sdm10_state *st,const double *in,int8_t *out,size_t n){
    if(!st||(n&&(!in||!out)))return SDM10_ARGUMENT;
    if(!environment())return SDM10_ENV;
    if(!valid(st))return SDM10_STATE;
    if(n>SIZE_MAX/sizeof(*in)||n>UINT64_MAX-st->samples)return SDM10_OVERFLOW;
    if(overlaps(st,sizeof(*st),in,n*sizeof(*in))||overlaps(st,sizeof(*st),out,n)||overlaps(in,n*sizeof(*in),out,n))return SDM10_ARGUMENT;
    /* Validate the entire block before touching either state or output. */
    for(size_t i=0;i<n;i++)if(!isfinite(in[i])||fabs(in[i])>SDM10_RHO)return SDM10_INPUT;
    const table *p=tables+st->table_index;
    /* The derived layout is specific to the immutable weights-bank leader. */
    if(p->anchored && p->horizon==8 && st->table_index==3) {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
#if defined(SDM10_PREFER_AVX512) && !defined(SDM10_DISABLE_AVX512)
        if(__builtin_cpu_supports("avx512f"))h8_avx512f(p,st->s,in,out,n,&st->interventions);
        else
#endif
        if(__builtin_cpu_supports("avx2"))h8_avx2(p,st->s,in,out,n,&st->interventions);
        else
#endif
        h8_portable(p,st->s,in,out,n,&st->interventions);
    } else if(p->anchored) {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(SDM10_DISABLE_AVX2)
        if(__builtin_cpu_supports("avx2"))
            block_avx2(p,st->s,in,out,n,&st->interventions);
        else
#endif
            block_scalar(p,st->s,in,out,n,&st->interventions);
    } else {
        for(size_t i=0;i<n;i++)out[i]=(int8_t)step(p,st->s,in[i],&st->interventions);
    }
    st->samples+=n;return SDM10_OK;
}
static void put64(uint8_t *p,uint64_t v){for(unsigned i=0;i<8;i++)p[i]=(uint8_t)(v>>(8*i));}
static uint64_t get64(const uint8_t *p){uint64_t v=0;for(unsigned i=0;i<8;i++)v|=(uint64_t)p[i]<<(8*i);return v;}
static uint32_t crc32(const uint8_t *p,size_t n){uint32_t c=UINT32_MAX;for(size_t i=0;i<n;i++){c^=p[i];for(unsigned k=0;k<8;k++)c=(c>>1)^(UINT32_C(0xedb88320)&(uint32_t)-(int32_t)(c&1));}return ~c;}
int sdm10_export(const sdm10_state *st,uint8_t out[SDM10_SNAPSHOT_BYTES]){
    if(!st||!out||overlaps(st,sizeof(*st),out,SDM10_SNAPSHOT_BYTES))return SDM10_ARGUMENT;
    if(!environment())return SDM10_ENV;
    if(!valid(st))return SDM10_STATE;
    uint8_t p[SDM10_SNAPSHOT_BYTES]={0};memcpy(p,"SDM10R3\0",8);memcpy(p+8,tables[st->table_index].identity,32);put64(p+40,st->samples);put64(p+48,st->interventions);
    for(unsigned i=0;i<N;i++){uint64_t w;memcpy(&w,st->s+i,8);put64(p+56+i*8,w);}
    /* Bytes 136..143 reserved for future schema; currently zero. */
    uint32_t crc=crc32(p,144);for(unsigned i=0;i<4;i++)p[144+i]=(uint8_t)(crc>>(8*i));memcpy(out,p,sizeof(p));return SDM10_OK;
}
int sdm10_import(sdm10_state *st,const uint8_t in[SDM10_SNAPSHOT_BYTES]){
    if(!st||!in||overlaps(st,sizeof(*st),in,SDM10_SNAPSHOT_BYTES))return SDM10_ARGUMENT;
    if(!environment())return SDM10_ENV;
    if(memcmp(in,"SDM10R3\0",8))return SDM10_SNAPSHOT;
    uint32_t got=0;for(unsigned i=0;i<4;i++)got|=(uint32_t)in[144+i]<<(8*i);
    if(got!=crc32(in,144))return SDM10_SNAPSHOT;
    for(unsigned i=136;i<144;i++)if(in[i])return SDM10_SNAPSHOT;
    unsigned index=0;while(index<TABLE_COUNT&&memcmp(in+8,tables[index].identity,32))index++;
    if(index==TABLE_COUNT)return SDM10_SNAPSHOT;
    sdm10_state tmp={0};tmp.magic=MAGIC;tmp.table_index=index;tmp.samples=get64(in+40);tmp.interventions=get64(in+48);
    for(unsigned i=0;i<N;i++){uint64_t w=get64(in+56+8*i);memcpy(tmp.s+i,&w,8);}
    if(!valid(&tmp))return SDM10_SNAPSHOT;
    *st=tmp;return SDM10_OK;
}
