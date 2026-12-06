/* Shared AVX/AVX2 planner: fixed-lane survivor assignment, combined score
 * recurrence and sibling-bounded cutoff.
 * The R4 independent-lane planner remains the out-of-domain fallback.
 * State advancement and rank generation are separate passes. Eight-lane
 * float keys only partition a conservatively widened rank interval.
 * Recover preferred siblings only after a certified separated cutoff.
 * In a full population-free beam evaluate both signs together; store
 * compact validity masks independently of the rank values.
 * Internal-window population admission is implied by the DC cap on a
 * certified input domain; exact DC advancement is deferred with state.
 * Approximate potentials only determine a conservative rank partition;
 * ambiguous ranks use original binary64 arithmetic and the original total
 * order. State/DC/history propagation remains exact. Exact cumulative
 * cost is reconstructed from the immutable root only for uncertain ranks.
 * The exact-rational certificate covers AVX separate mul/add and AVX2
 * explicit FMA in approximate rank arithmetic only.
 * Derived from avx2_fast/overlap_simd.inc; imported R6/R8/R13 files remain unchanged. */
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#include <string.h>
#include <stdlib.h>
#if FLT_RADIX != 2 || FLT_MANT_DIG != 24 || FLT_MAX_EXP != 128
#error AVX rank partition requires IEEE binary32
#endif
#ifdef SDM7_AVX2_PLANNER
#include <stdatomic.h>
#define SIMD_ATTR __attribute__((target("avx2,fma,bmi2,popcnt")))
/* Speculative work is advisory, never an input to rank selection. */
typedef void (*prefix_hook)(void *,const uint64_t *,unsigned);
#define SPEC_PARAMS ,prefix_hook hook,void *opaque,const atomic_int *cancel
#define SPEC_ARGS ,hook,opaque,cancel
#define SPEC_SERIAL ,NULL,NULL,NULL
#else
#define SIMD_ATTR __attribute__((target("avx,ssse3,popcnt")))
#define SPEC_PARAMS
#define SPEC_ARGS
#define SPEC_SERIAL
#endif
typedef __m256d V;
#define ADD(a,b) _mm256_add_pd((a),(b))
#define SUB(a,b) _mm256_sub_pd((a),(b))
#define MUL(a,b) _mm256_mul_pd((a),(b))
#define B(x) _mm256_set1_pd((x))
#define ABS(x) _mm256_andnot_pd(B(-0.0),(x))
#define LD(x) _mm256_load_pd(x)
#define ST(x,v) _mm256_store_pd((x),(v))
#define CMP(a,b,op) ((unsigned)_mm256_movemask_pd(_mm256_cmp_pd((a),(b),(op))))
#define PC(v) __builtin_popcountll(v)
/* All callers have a nonzero mask. Spell out legacy BSF rather than let
 * compilers emit the REP-BSF encoding decoded as TZCNT on BMI1 CPUs.
 * This keeps the Sandy Bridge instruction floor explicit. */
static inline unsigned first_bit(uint64_t mask){
    uint64_t index;
    __asm__("bsfq %1,%0" : "=r"(index) : "rm"(mask) : "cc");
    return (unsigned)index;
}
#define CT(v) first_bit(v)
/* All callers supply a four-bit mask. A lookup avoids three dependent
 * integer vector operations per blend; bit patterns are exact. */
static const _Alignas(32) int64_t lane_masks[16][4] = {
    {0, 0, 0, 0},
    {-1, 0, 0, 0},
    {0, -1, 0, 0},
    {-1, -1, 0, 0},
    {0, 0, -1, 0},
    {-1, 0, -1, 0},
    {0, -1, -1, 0},
    {-1, -1, -1, 0},
    {0, 0, 0, -1},
    {-1, 0, 0, -1},
    {0, -1, 0, -1},
    {-1, -1, 0, -1},
    {0, 0, -1, -1},
    {-1, 0, -1, -1},
    {0, -1, -1, -1},
    {-1, -1, -1, -1},
 };
/* Low 27 bits carry history; high five bits carry its population.
 * A positive decision contributes one bit and one count. */
static const _Alignas(16) uint32_t packed_bits[16][4] = {
    {0u, 0u, 0u, 0u},
    {0x08000001u, 0u, 0u, 0u},
    {0u, 0x08000001u, 0u, 0u},
    {0x08000001u, 0x08000001u, 0u, 0u},
    {0u, 0u, 0x08000001u, 0u},
    {0x08000001u, 0u, 0x08000001u, 0u},
    {0u, 0x08000001u, 0x08000001u, 0u},
    {0x08000001u, 0x08000001u, 0x08000001u, 0u},
    {0u, 0u, 0u, 0x08000001u},
    {0x08000001u, 0u, 0u, 0x08000001u},
    {0u, 0x08000001u, 0u, 0x08000001u},
    {0x08000001u, 0x08000001u, 0u, 0x08000001u},
    {0u, 0u, 0x08000001u, 0x08000001u},
    {0x08000001u, 0u, 0x08000001u, 0x08000001u},
    {0u, 0x08000001u, 0x08000001u, 0x08000001u},
    {0x08000001u, 0x08000001u, 0x08000001u, 0x08000001u},
};
/* Exact sign vectors avoid constructing a variable blend at every layer. */
static const _Alignas(32) double y_table[16][4] = {
    {-1., -1., -1., -1.},
    {1., -1., -1., -1.},
    {-1., 1., -1., -1.},
    {1., 1., -1., -1.},
    {-1., -1., 1., -1.},
    {1., -1., 1., -1.},
    {-1., 1., 1., -1.},
    {1., 1., 1., -1.},
    {-1., -1., -1., 1.},
    {1., -1., -1., 1.},
    {-1., 1., -1., 1.},
    {1., 1., -1., 1.},
    {-1., -1., 1., 1.},
    {1., -1., 1., 1.},
    {-1., 1., 1., 1.},
    {1., 1., 1., 1.},
};
static SIMD_ATTR inline V mask4(unsigned m){return _mm256_castsi256_pd(_mm256_load_si256((const __m256i *)lane_masks[m & 15u]));}
static SIMD_ATTR inline V blend4(unsigned m,V a,V b){return _mm256_blendv_pd(a,b,mask4(m));}
/* Four 32-bit histories and populations use VEX.128 operations; no
 * 256-bit integer instruction or legacy-SSE/AVX transition is needed. */
static SIMD_ATTR inline unsigned population_mask(__m128i p,int bit){
    __m128i bad=_mm_or_si128(_mm_cmpgt_epi32(_mm_set1_epi32(4-bit),p),_mm_cmpgt_epi32(p,_mm_set1_epi32(24-bit)));
    return 15u ^ (unsigned)_mm_movemask_ps(_mm_castsi128_ps(bad));
}
/* A partition in the exact key order. We deliberately do not sort survivors:
 * a path has no dependency on the other paths' traversal order. */
/* Compare the twelve four-lane child groups and assemble their masks. Arrays are initialized even for skipped lanes; active masks
 * remove those lanes before partitioning. */
static SIMD_ATTR inline uint64_t ranks_lt(const double *rank,double pivot){V key=B(pivot);uint64_t mask=0;for(int g=0;g<12;g++)mask|=(uint64_t)CMP(LD(rank+4*g),key,_CMP_LT_OQ)<<(4*g);return mask;}
static SIMD_ATTR inline uint64_t ranks_eq(const double *rank,double pivot){V key=B(pivot);uint64_t mask=0;for(int g=0;g<12;g++)mask|=(uint64_t)CMP(LD(rank+4*g),key,_CMP_EQ_OQ)<<(4*g);return mask;}
static SIMD_ATTR inline uint64_t select_mask(uint64_t active, int w, const double *rank, const uint64_t *hi, const uint64_t *lo, int groups,double *guess) {
    (void)groups;uint64_t chosen=0;
    if(*guess>0. && PC(active)>w){
        double pivot=*guess+0.75;uint64_t less=active&ranks_lt(rank,pivot);int count=PC(less);
        if(count==w){*guess=pivot;return less;}
        if(count>w){active=less;}else if(count){chosen=less;w-=count;active&=~less;}
    }
    while(PC(active)>w){
        int a=CT(active),b=63-__builtin_clzll(active);
        int c=CT(active & (~UINT64_C(0)<<((a+b)/2))),p;
        double ra=rank[a],rb=rank[b],rc=rank[c];
        p=ra<rb?(rb<rc?b:ra<rc?c:a):(ra<rc?a:rb<rc?c:b);
        *guess=rank[p];uint64_t less=active&ranks_lt(rank,rank[p]);int count=PC(less);
        if(count==w)return chosen|less;
        if(count>w){active=less;continue;}
        uint64_t equal=active&ranks_eq(rank,rank[p]);int ties=PC(equal);
        if(count+ties<=w){chosen|=less|equal;w-=count+ties;if(!w)return chosen;active&=~(less|equal);continue;}
        chosen|=less;w-=count;
        while(w--){int best=CT(equal);uint64_t m=equal&(equal-1);while(m){int i=CT(m);m&=m-1;if(hi[i]<hi[best]||(hi[i]==hi[best]&&lo[i]<lo[best]))best=i;}uint64_t bit=UINT64_C(1)<<best;chosen|=bit;equal&=~bit;}
        return chosen;
    }
    return chosen|active;
}

#ifdef SDM7_PROFILE
#include <x86intrin.h>
static _Thread_local uint64_t profile_cycles[4];
static inline uint64_t tick(void){unsigned u;_mm_lfence();uint64_t t=__rdtscp(&u);_mm_lfence();return t;}
void sdm7_profile_read(uint64_t *out){for(int i=0;i<4;i++)out[i]=profile_cycles[i];}
#define PSTART uint64_t pt=tick()
#define PEND(i) do{uint64_t pe=tick();profile_cycles[i]+=pe-pt;pt=pe;}while(0)
#define PCOUNT profile_cycles[3]++
#else
#define PSTART ((void)0)
#define PEND(i) ((void)0)
#define PCOUNT ((void)0)
#endif

#include "pinned.inc"
/* Rounded terminal-scaled Lyapunov coefficients and 1 + terminal*norm.
 * The certificate verifies these against the frozen rank_lyap table. */
static const double score_cross[7]={0x1.1695d7dd48250p-1,-0x1.ec0085df2af1ap+2,-0x1.4b9837a2955afp+2,-0x1.4ee928efc14a2p+2,-0x1.b94dec98d4666p+1,-0x1.868427abacb51p+1,-0x1.96ecd878126d4p+0};
static const double score_alpha=0x1.25a575f752095p+1;
/* Factored sibling polynomial: K=(alpha-terminal)*C-terminal*cross_lyap.
 * The exact-rational certificate bounds coefficient and evaluation errors. */
static const double score_center[7]={0x1.0000000000002p+0,0x1.2769a06d69fb2p+3,0x1.4b9837a2955afp+2,0x1.b1bbe3eb6a4ecp+2,0x1.b94dec98d4666p+1,0x1.2614ced17f5f3p+2,0x1.96ecd878126d4p+0};
#define R5_DOMAIN 0x1p+2
#define INTERNAL_POP_INPUT_MAX 0x1.ffffcp-2
#define INTERNAL_POP_FIRST_LAYER 28
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
#include <assert.h>
#endif
/* The approximate score carries both cumulative cost and potential.
 * Exact rank is needed only in the uncertainty band. Reconstruct its
 * reference cumulative cost from the immutable root and path bits.
 * Each replay visits at most 128 samples; there is no unbounded search. */
typedef struct { const double *state, *input; double dc, d0; } rank_root;
static double exact_replay_rank(const rank_root *root,uint64_t low,uint64_t high,int k,int bit){
    double t[7],q,e,cost=0.,d=root->d0;memcpy(t,root->state,sizeof(t));
    for(int j=0;j<=k;j++){
        double input=root->input?root->input[j]:root->dc;
        int b=j==k?bit:(int)((j<64?low>>j:high>>(j-64))&1u);
        int y=b?1:-1;
        advance(&pinned_c,t,quantizer_input(t,input),y,&q,&e);
        d=d+((double)y-input);cost=cost+(e*e+(pinned_p.dcpen*d)*d);
    }
    double energy=0.;for(int j=0;j<7;j++){double z=0.;for(int l=j;l<7;l++)z=z+pinned_p.L[j][l]*t[l];energy=energy+z*z;}
    return cost+pinned_p.terminal*energy;
}
static SIMD_ATTR inline double cutoff_pivot(uint64_t active,int w,const double *rank,double guess){
    if(guess>0.){double pivot=guess+0.25;uint64_t less=active&ranks_lt(rank,pivot);int count=PC(less);if(count==w)return pivot;if(count>w)active=less;else if(count){w-=count;active&=~less;}}
    for(;;){
        int total=PC(active);
        if(w==1||w>=total-1){
            double v=rank[CT(active)];uint64_t m=active&(active-1);
            if(w==1){while(m){double u=rank[CT(m)];m&=m-1;if(u<v)v=u;}}
            else{while(m){double u=rank[CT(m)];m&=m-1;if(u>v)v=u;}}
            return v;
        }
        if(total<=8){double v[8];int n=0;while(active){double x=rank[CT(active)];active&=active-1;int j=n;while(j&&x<v[j-1]){v[j]=v[j-1];j--;}v[j]=x;n++;}return v[w-1];}
        int a=CT(active),b=63-__builtin_clzll(active),c=CT(active&(~UINT64_C(0)<<((a+b)/2)));
        double ra=rank[a],rb=rank[b],rc=rank[c],pivot=ra<rb?(rb<rc?rb:ra<rc?rc:ra):(ra<rc?ra:rb<rc?rc:rb);
        uint64_t less=active&ranks_lt(rank,pivot);int count=PC(less);
        if(count==w)return pivot;
        if(count>w){active=less;continue;}
        uint64_t equal=active&ranks_eq(rank,pivot);int ties=PC(equal);
        if(count+ties>=w)return pivot;
        w-=count+ties;active&=~(less|equal);
    }
}
#define R5_EPS 0x1p-14 /* separately verified for AVX mul/add */
static SIMD_ATTR inline uint64_t ranks_le(const double *rank,double pivot){V key=B(pivot);uint64_t mask=0;for(int g=0;g<12;g++)mask|=(uint64_t)CMP(LD(rank+4*g),key,_CMP_LE_OQ)<<(4*g);return mask;}
/* Compute both cutoff masks in a single traversal of the rank array. */
static SIMD_ATTR inline void ranks_range(const double *rank,double lower,double upper,uint64_t *below,uint64_t *high){
    V lo=B(lower),hi=B(upper);uint64_t a=0,b=0;
    for(int g=0;g<12;g++){V v=LD(rank+4*g);a|=(uint64_t)CMP(v,lo,_CMP_LT_OQ)<<(4*g);b|=(uint64_t)CMP(v,hi,_CMP_LT_OQ)<<(4*g);}
    *below=a;*high=b;
}
/* Binary32 partition is used only for ordering the search interval. Ranks and
 * the score recurrence remain binary64. Round-to-nearest conversion is
 * monotone: < cast(lower) is a subset of < lower, and <= cast(upper)
 * is a superset of < upper. The band also covers the entire pivot
 * rounding bucket, not merely the binary64 rank-error margin. */
static SIMD_ATTR inline uint64_t float_lt(const float *rank,float pivot){
    __m256 key=_mm256_set1_ps(pivot);uint64_t mask=0;
    for(int g=0;g<6;g++)mask|=(uint64_t)_mm256_movemask_ps(_mm256_cmp_ps(_mm256_load_ps(rank+8*g),key,_CMP_LT_OQ))<<(8*g);
    return mask;
}
static SIMD_ATTR inline uint64_t float_le(const float *rank,float pivot){
    __m256 key=_mm256_set1_ps(pivot);uint64_t mask=0;
    for(int g=0;g<6;g++)mask|=(uint64_t)_mm256_movemask_ps(_mm256_cmp_ps(_mm256_load_ps(rank+8*g),key,_CMP_LE_OQ))<<(8*g);
    return mask;
}
static SIMD_ATTR inline void float_range(const float *rank,float lower,float upper,uint64_t *sure,uint64_t *maybe){
    __m256 lo=_mm256_set1_ps(lower),hi=_mm256_set1_ps(upper);uint64_t a=0,b=0;
    for(int g=0;g<6;g++){
        __m256 v=_mm256_load_ps(rank+8*g);
        a|=(uint64_t)_mm256_movemask_ps(_mm256_cmp_ps(v,lo,_CMP_LT_OQ))<<(8*g);
        b|=(uint64_t)_mm256_movemask_ps(_mm256_cmp_ps(v,hi,_CMP_LE_OQ))<<(8*g);
    }
    *sure=a;*maybe=b;
}
static SIMD_ATTR inline float float_pivot(uint64_t active,int w,const float *rank,float guess){
    if(guess>0.f){uint64_t less=active&float_lt(rank,guess);int count=PC(less);if(count==w)return guess;if(count>w)active=less;else if(count){w-=count;active&=~less;}}
    for(;;){
        int total=PC(active);
        if(w==1||w>=total-1){
            float v=rank[CT(active)];uint64_t m=active&(active-1);
            if(w==1){while(m){float u=rank[CT(m)];m&=m-1;if(u<v)v=u;}}
            else{while(m){float u=rank[CT(m)];m&=m-1;if(u>v)v=u;}}
            return v;
        }
        if(total<=8){float v[8];int n=0;while(active){float x=rank[CT(active)];active&=active-1;int j=n;while(j&&x<v[j-1]){v[j]=v[j-1];j--;}v[j]=x;n++;}return v[w-1];}
        int a=CT(active),b=63-__builtin_clzll(active),c=CT(active&(~UINT64_C(0)<<((a+b)/2)));
        float ra=rank[a],rb=rank[b],rc=rank[c],pivot=ra<rb?(rb<rc?rb:ra<rc?rc:ra):(ra<rc?ra:rb<rc?rc:rb);
        uint64_t less=active&float_lt(rank,pivot);int count=PC(less);
        if(count==w)return pivot;
        if(count>w){active=less;continue;}
        uint64_t le=active&float_le(rank,pivot);int nle=PC(le);
        if(nle>=w)return pivot;
        w-=nle;active&=~le;
    }
}
/* Return a conservatively classified band; no binary64 arithmetic in
 * the score recurrence is changed. A defensive count check selects the
 * existing binary64 path if any interval assumptions fail. */
static SIMD_ATTR inline int classify_float(uint64_t valid,int w,const float *f,double lower,double upper,double *guess,uint64_t *sure,uint64_t *maybe){
    float lo=(float)lower,hi=(float)upper,mid=(float)(lower+(upper-lower)*.5),pivot;
    uint64_t less=valid&float_lt(f,mid);int n=PC(less);
    if(n==w)pivot=mid;
    else if(n>w){
        uint64_t below=valid&float_lt(f,lo);int nb=PC(below);
        if(nb==w)pivot=lo;
        else if(nb<w && !(below&~less))pivot=float_pivot(less&~below,w-nb,f,(float)(((double)lo+mid)*.5));
        else return 0;
    }else{
        uint64_t high=valid&float_le(f,hi);
        if(PC(high)<w || (less&~high))return 0;
        pivot=float_pivot(high&~less,w-n,f,(float)(((double)mid+hi)*.5));
    }
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
    if(PC(valid&float_lt(f,pivot))>w || PC(valid&float_le(f,pivot))<w)abort();
#endif
    double dp=(double)pivot;
    /* A float pivot brackets the requested order statistic in rounded
     * key space. A value rounding to that pivot may differ from it by
     * up to half an adjacent float spacing (including at powers of two).
     * The deliberately wider dyadic allowance covers this bucket and
     * leaves the existing binary64 separation margin intact. Strict
     * lower and inclusive upper comparisons are outward-conservative. */
    double pad=R5_EPS+(fabs(dp)+1.)*0x1p-24;
    float_range(f,(float)(dp-pad),(float)(dp+pad),sure,maybe);
    *sure&=valid;*maybe&=valid;
    if(PC(*sure)>w||PC(*maybe)<w)return 0;
    *guess=dp;return 1;
}
/* Called only when the sibling gap exceeds R5_EPS. Each parent has a
 * legal child. Recover its lower ranked legal child from the original
 * binary64 ranks, even when invalid slots hold stale or computed ranks.
 * The certified gap separates all minima from all non-minima. */
static SIMD_ATTR inline uint64_t preferred_pairs(uint64_t valid,const double *rank){
    uint32_t n=(uint32_t)valid&0xffffffu,p=(uint32_t)(valid>>24),pos=0;
    for(int j=0;j<24;j+=4)pos|=CMP(LD(rank+j+24),LD(rank+j),_CMP_LT_OQ)<<j;
    pos=p&(pos|~n);return ((uint64_t)pos<<24)|(n&~pos);
}
static SIMD_ATTR inline uint64_t certify_bounded(uint64_t valid,int w,double *rank,const float *rankf,const uint64_t *bits,const uint64_t *upper,const rank_root *root,int k,double *guess,double lower,double upper_bound,int bracket){
    if(PC(valid)<=w)return valid;
    double pivot;uint64_t sure,maybe;
    if(bracket && w==24){
        if(upper_bound<lower){
            if(lower-upper_bound>R5_EPS){*guess=isfinite(lower)?upper_bound+(lower-upper_bound)*.5:upper_bound;return preferred_pairs(valid,rank);}
            pivot=upper_bound;
        }else{
            if(classify_float(valid,w,rankf,lower,upper_bound,guess,&sure,&maybe))goto classified;
            /* First try an interior pivot. A miss needs only one more
             * sibling-bound scan before continuing the partition. */
            double mid=lower+(upper_bound-lower)*.5;
            uint64_t less=valid&ranks_lt(rank,mid);int n=PC(less);
            if(n==w)pivot=mid;
            else if(n>w){
                uint64_t below=valid&ranks_lt(rank,lower);int nb=PC(below);
                if(nb==w)pivot=lower;
                else pivot=cutoff_pivot(less&~below,w-nb,rank,(lower+mid)*.5-.25);
            }else{
                uint64_t high=valid&ranks_le(rank,upper_bound);
                pivot=cutoff_pivot(high&~less,w-n,rank,(mid+upper_bound)*.5-.25);
            }
        }
    }else pivot=cutoff_pivot(valid,w,rank,*guess);
    *guess=pivot;
    ranks_range(rank,pivot-R5_EPS,pivot+R5_EPS,&sure,&maybe);sure&=valid;maybe&=valid;
classified:;
    uint64_t band=maybe&~sure;int left=w-PC(sure);
    if(left==0)return sure;
    if(left==PC(band))return maybe;
    /* Exact ranks are also valid score resets. Their error relative to the
     * ideal combined score is covered by the same certificate. */
    uint64_t hi[48],lo[48];
    for(uint64_t m=band;m;m&=m-1){
        int i=CT(m),j=i%24;uint64_t bit=i>=24;
        rank[i]=exact_replay_rank(root,bits[j],upper[j],k,(int)bit);
        lo[i]=bits[j]|(k<64?bit<<k:0);
        hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;
    }
    double unused=0.;return sure|select_mask(band,left,rank,hi,lo,6,&unused);
}
#ifdef SDM7_R5_VERIFY_RANK
static double debug_parent_rank(const double st[7][32],const double *cost,const double *ds,double input,int i){
    int j=i%24,y=i>=24?1:-1;double t[7],q,e;
    for(int l=0;l<7;l++)t[l]=st[l][j];
    advance(&pinned_c,t,quantizer_input(t,input),y,&q,&e);
    double d=ds[j]+((double)y-input);
    double cv=cost[j]+(e*e+(pinned_p.dcpen*d)*d);
    double energy=0.;for(int l=0;l<7;l++){double z=0.;for(int m=l;m<7;m++)z=z+pinned_p.L[l][m]*t[m];energy=energy+z*z;}
    return cv+pinned_p.terminal*energy;
}
/* Debug-only independent scalar exact selection on every explored layer.
 * Never compiled into the timed or soak libraries. */
static uint64_t check_exact_layer(uint64_t valid,int w,const double *rank,const uint64_t *bits,const uint64_t *upper,const double st[7][32],const double *cost,const double *ds,double input,int k){
    int order[48],n=0;double rr[48];uint64_t hi[48],lo[48];
    uint64_t m=valid;while(m){int i=CT(m);m&=m-1;rr[i]=debug_parent_rank(st,cost,ds,input,i);assert(isfinite(rr[i])&&fabs(rr[i]-rank[i])<=0x1.5p-18);
        int j=i%24;uint64_t bit=i>=24;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;
        int pos=n;while(pos){int q=order[pos-1];if(rr[q]<rr[i]||(rr[q]==rr[i]&&(hi[q]<hi[i]||(hi[q]==hi[i]&&lo[q]<=lo[i]))))break;order[pos]=q;pos--;}order[pos]=i;n++;
    }
    uint64_t selected=0;for(int j=0;j<n&&j<w;j++)selected|=UINT64_C(1)<<order[j];return selected;
}
#endif
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
/* Test-only: independently reconstruct a complete prefix using scalar
 * reference arithmetic. This catches stale slot, path-code, metadata and
 * pending-advance defects even if they do not alter the final winner. */
static double verify_fixed_lane(const double *root,const double *x,double dc,double d0,int k,uint64_t low,uint64_t high,const double st[7][32],const double *ds,int lane,uint32_t root_history,uint32_t history,uint32_t population){
    double v[7];memcpy(v,root,sizeof(v));double d=d0,cost=0.;uint32_t h=root_history&0x7ffffffu;
    for(int j=0;j<k;j++){
        double input=x?x[j]:dc;int y=((j<64?low>>j:high>>(j-64))&1u)?1:-1;
        double q=quantizer_input(v,input),e;advance(&pinned_c,v,q,y,&q,&e);
        d=d+((double)y-input);cost=cost+(e*e+(pinned_p.dcpen*d)*d);
        h=((h<<1)|(unsigned)(y>0))&0x7ffffffu;
    }
    for(int j=0;j<7;j++)assert(memcmp(v+j,st[j]+lane,sizeof(double))==0);
    assert(memcmp(&d,ds+lane,sizeof(double))==0);
    assert(h==history && (unsigned)__builtin_popcount(h)==population);
    return cost;
}
#endif
typedef __m256d H;
#define HADD _mm256_add_pd
#define HSUB _mm256_sub_pd
#define HMUL _mm256_mul_pd
#define HB _mm256_set1_pd
#define HABS(x) _mm256_andnot_pd(HB(-0.0),(x))
#define HLD _mm256_load_pd
#define HST _mm256_store_pd
#define HCMP CMP
/* Only explicitly designated approximate rank operations may fuse. */
#ifdef SDM7_AVX2_PLANNER
#define HFMA(a,b,c) _mm256_fmadd_pd((a),(b),(c))
#else
#define HFMA(a,b,c) HADD(HMUL((a),(b)),(c))
#endif
static SIMD_ATTR inline double max4(H a){H b=_mm256_permute2f128_pd(a,a,1);a=_mm256_max_pd(a,b);b=_mm256_permute_pd(a,5);return _mm_cvtsd_f64(_mm256_castpd256_pd128(_mm256_max_pd(a,b)));}
static SIMD_ATTR inline double min4(H a){H b=_mm256_permute2f128_pd(a,a,1);a=_mm256_min_pd(a,b);b=_mm256_permute_pd(a,5);return _mm_cvtsd_f64(_mm256_castpd256_pd128(_mm256_min_pd(a,b)));}
/* One shared implementation for sparse/warm-up and full steady layers.
 * Constant full/enforce_pop parameters let the compiler specialize the
 * hot loop; the debug build uses the same calls and checks both paths. */
typedef struct { uint64_t valid; H maxmin,minmax; } layer_masks;
static SIMD_ATTR __attribute__((always_inline)) inline layer_masks generate_layer(
    double st[7][32], double *ds, double *score, uint64_t *bits, uint64_t *upper, uint32_t *history,
    double *rank, float *rankf, double *qv, const sdm7_stats *r,
    int k, uint32_t active, uint32_t pending, H xi, H prev, int bracket, int full,
    int population_required,int enforce_pop,
    const double *s,const double *x,double dc,double d,double *debug_cost){
    const sdm7_viability *p=&pinned_p;uint32_t vn=0,vp=0;H maxmin=HB(-INFINITY),minmax=HB(INFINITY);
    (void)r;(void)s;(void)x;(void)dc;(void)d;(void)debug_cost;(void)population_required;
    const H center_input=HMUL(HB(score_alpha+p->terminal),xi);
    const H rank_constant=HSUB(HB(score_alpha+p->dcpen),HMUL(HB(p->terminal),HMUL(xi,xi)));
    const H slope_input=HMUL(HB(2.*p->terminal),xi);
        for(int h=0;h<6;h++){
            const int j=4*h;unsigned parent=full?15u:(unsigned)((active>>j)&15u);if(!parent)continue;
            H a=HLD(st[0]+j),b=HLD(st[1]+j),cc=HLD(st[2]+j),dd=HLD(st[3]+j),ee=HLD(st[4]+j),f=HLD(st[5]+j),gg=HLD(st[6]+j);
            H dc0=HLD(ds+j);
            /* Consume the prior selection exactly once, then reuse the
             * resulting registers for current-layer child evaluation. */
            if(full||k){
                unsigned posmask=(unsigned)((pending>>j)&15u);
                H y=HLD(y_table[posmask]),u=HSUB(y,HLD(qv+j)),v=HADD(u,a);
                /* The parent's DC was copied before advancement, just like its
                 * state. Recompute the selected child's original two rounded
                 * operations, rather than store/merge 48 child DC values. */
                dc0=HADD(dc0,HSUB(y,prev));HST(ds+j,dc0);
                const sdm7_coeff *c=&pinned_c;
                a=HSUB(HMUL(HB(c->c[0][0]),u),HMUL(HB(c->c[0][2]),v));u=v;
                v=HADD(u,b);b=HADD(HSUB(HMUL(HB(c->c[1][0]),u),HMUL(HB(c->c[1][2]),v)),cc);cc=HSUB(HMUL(HB(c->c[1][1]),u),HMUL(HB(c->c[1][3]),v));u=v;
                v=HADD(u,dd);dd=HADD(HSUB(HMUL(HB(c->c[2][0]),u),HMUL(HB(c->c[2][2]),v)),ee);ee=HSUB(HMUL(HB(c->c[2][1]),u),HMUL(HB(c->c[2][3]),v));u=v;
                v=HADD(u,f);f=HADD(HSUB(HMUL(HB(c->c[3][0]),u),HMUL(HB(c->c[3][2]),v)),gg);gg=HSUB(HMUL(HB(c->c[3][1]),u),HMUL(HB(c->c[3][3]),v));
                HST(st[0]+j,a);HST(st[1]+j,b);HST(st[2]+j,cc);HST(st[3]+j,dd);HST(st[4]+j,ee);HST(st[5]+j,f);HST(st[6]+j,gg);
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
                if(1){ /* debug independently tracks every population */
#else
                if(population_required){
#endif
                /* Remove the departing bit from the count, shift the
                 * history, then add the incoming bit and count together. */
                __m128i hist=_mm_load_si128((const __m128i *)(history+j));
                __m128i shifted=_mm_slli_epi32(hist,1);
                __m128i old=_mm_and_si128(shifted,_mm_set1_epi32(0x08000000));
                __m128i next=_mm_or_si128(_mm_and_si128(hist,_mm_set1_epi32((int)0xf8000000u)),_mm_and_si128(shifted,_mm_set1_epi32(0x07ffffff)));
                next=_mm_add_epi32(_mm_sub_epi32(next,old),_mm_load_si128((const __m128i *)packed_bits[posmask]));
                _mm_store_si128((__m128i *)(history+j),next);
                }
                uint64_t *code=(k<=64?bits:upper)+j;
                const uint64_t one=UINT64_C(1)<<((k-1)&63);
                /* AVX FP bitwise operations on opaque integer codes; no FP arithmetic. */
                V codes=_mm256_castsi256_pd(_mm256_load_si256((const __m256i *)code));
                V add=_mm256_castsi256_pd(_mm256_set1_epi64x((long long)one));
                _mm256_store_si256((__m256i *)code,_mm256_castpd_si256(_mm256_or_pd(codes,_mm256_and_pd(mask4(posmask),add))));
            }
        }
        for(int h=0;h<6;h++){
            const int j=4*h;unsigned parent=full?15u:(unsigned)((active>>j)&15u);if(!parent)continue;
            H a=HLD(st[0]+j),b=HLD(st[1]+j),cc=HLD(st[2]+j),dd=HLD(st[3]+j),ee=HLD(st[4]+j),f=HLD(st[5]+j),gg=HLD(st[6]+j),dc0=HLD(ds+j);
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
            for(unsigned m=parent;m;m&=m-1){
                int lane=j+CT(m);
                double cv=verify_fixed_lane(s,x,dc,d,k,bits[lane],upper[lane],(const double (*)[32])st,ds,lane,r->history,history[lane]&0x7ffffffu,history[lane]>>27);
#ifdef SDM7_R5_VERIFY_RANK
                debug_cost[lane]=cv;
#else
                (void)cv;
#endif
            }
#endif
            H cs=HADD(HADD(HADD(a,b),dd),f),q=HADD(xi,cs);HST(qv+j,q);
            parent&=HCMP(HABS(q),HB(p->q_cap),_CMP_LE_OQ);
            if(!parent)continue;

            /* Path code is oldest-first in the low bits. Before adding this
             * child, count the 27 immediately preceding bits. */
            __m128i pop=_mm_srli_epi32(_mm_load_si128((const __m128i *)(history+j)),27);
            H cross=HFMA(HB(score_cross[6]),gg,HFMA(HB(score_cross[5]),f,HFMA(HB(score_cross[4]),ee,HFMA(HB(score_cross[3]),dd,HFMA(HB(score_cross[2]),cc,HFMA(HB(score_cross[1]),b,HMUL(HB(score_cross[0]),a)))))));
            /* score = cumulative cost + terminal * potential, approximately.
             * Exact state and DC arithmetic above are not reassociated. */
            H base=HSUB(HLD(score+j),HMUL(HB(p->terminal),HMUL(cs,cs)));
            H neg_rank=HB(INFINITY),pos_rank=HB(INFINITY);
            /* The full population-free path has k>0. Both child DC
             * updates use the original two rounded operations. Invalid
             * child ranks may be computed and stored but never admitted;
             * the masked FP environment gate permits those operations. */
            if(full && !enforce_pop){
                H dn=HADD(dc0,HSUB(HB(-1.),xi)),dp=HADD(dc0,HSUB(HB(1.),xi));
                H nm=_mm256_cmp_pd(dn,HB(-p->dc_cap),_CMP_GE_OQ),pm=_mm256_cmp_pd(dp,HB(p->dc_cap),_CMP_LE_OQ);
                unsigned n=parent&(unsigned)_mm256_movemask_pd(nm),m=parent&(unsigned)_mm256_movemask_pd(pm);
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
                assert(k>0 && !population_required);
                _Alignas(32) double actual_dc[2][4];HST(actual_dc[0],dn);HST(actual_dc[1],dp);
                for(int bit=0;bit<2;bit++){
                    unsigned expected_mask=0;double y=bit?1.:-1.;
                    for(unsigned lanes=parent;lanes;lanes&=lanes-1){
                        unsigned lane=CT(lanes);int idx=j+(int)lane;
                        double ref_dc=ds[idx]+(y-(x?x[k]:dc));
                        unsigned count=(unsigned)__builtin_popcount(history[idx]&0x7ffffffu)+(unsigned)bit;
                        assert(memcmp(&ref_dc,&actual_dc[bit][lane],sizeof(double))==0);
                        if(fabs(ref_dc)<=p->dc_cap &&
                           (r->samples+(uint64_t)k<27 || (count>=4 && count<=24)))
                            expected_mask|=1u<<lane;
                    }
                    assert(expected_mask==(bit?m:n));
                }
#endif
                /* Common term and signed slope of the sibling quadratic.
                 * Only approximate ranks use this identity; admission,
                 * replay and committed arithmetic retain the reference order. */
                H h=HADD(HADD(HADD(HMUL(HB(score_center[0]),a),HMUL(HB(score_center[1]),b)),HADD(HMUL(HB(score_center[2]),cc),HMUL(HB(score_center[3]),dd))),HADD(HADD(HMUL(HB(score_center[4]),ee),HMUL(HB(score_center[5]),f)),HFMA(HB(score_center[6]),gg,center_input)));
                H center_dc=HSUB(dc0,xi),dc_scaled=HMUL(HB(p->dcpen),center_dc);
#ifdef SDM7_AVX2_PLANNER
                H common=HADD(HADD(HLD(score+j),rank_constant),HFMA(q,h,HMUL(dc_scaled,center_dc)));
                H slope=HADD(HSUB(_mm256_fnmadd_pd(HB(score_alpha+p->terminal),q,slope_input),h),HADD(dc_scaled,dc_scaled));
#else
                H common=HADD(HADD(HLD(score+j),rank_constant),HADD(HMUL(q,h),HMUL(dc_scaled,center_dc)));
                H slope=HADD(HSUB(HSUB(slope_input,HMUL(HB(score_alpha+p->terminal),q)),h),HADD(dc_scaled,dc_scaled));
#endif
                H rn=HSUB(common,slope),rp=HADD(common,slope);
                HST(rank+j,rn);HST(rank+j+24,rp);
                _mm_store_ps(rankf+j,_mm256_cvtpd_ps(rn));_mm_store_ps(rankf+j+24,_mm256_cvtpd_ps(rp));
                vn|=n<<j;vp|=m<<j;
                if((n&m)==15u){neg_rank=rn;pos_rank=rp;}
                else{neg_rank=blend4(n,neg_rank,rn);pos_rank=blend4(m,pos_rank,rp);}
            }else
            for(int bit=0;bit<2;bit++){
                /* Compact mask: negative children 0..23, positive 24..47. */
                int i=j+24*bit;double y=bit?1.:-1.;
                unsigned mask=parent;
                if(enforce_pop){mask&=population_mask(pop,bit);}
                H dv=HADD(dc0,HSUB(HB(y),xi));
                /* After layer zero every live parent has admitted DC.
                 * Positive increments cannot violate the lower cap, nor
                 * negative increments the upper cap. The root uses both. */
                if(full||k){
                    if(bit)mask&=HCMP(dv,HB(p->dc_cap),_CMP_LE_OQ);
                    else mask&=HCMP(dv,HB(-p->dc_cap),_CMP_GE_OQ);
                }else mask&=HCMP(HABS(dv),HB(p->dc_cap),_CMP_LE_OQ);
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
                /* Independent scalar admission check, including the omitted
                 * population test. verify_fixed_lane already independently
                 * reconstructed history and DC from the root prefix. */
                unsigned expected_mask=0;
                _Alignas(32) double actual_dc[4];HST(actual_dc,dv);
                for(unsigned m=parent;m;m&=m-1){
                    unsigned lane=CT(m);int idx=j+(int)lane;
                    double ref_dc=ds[idx]+(y-(x?x[k]:dc));
                    unsigned count=(unsigned)__builtin_popcount(history[idx]&0x7ffffffu)+(unsigned)bit;
                    assert(memcmp(&ref_dc,actual_dc+lane,sizeof(double))==0);
                    if(fabs(ref_dc)<=p->dc_cap &&
                       (r->samples+(uint64_t)k<27 || (count>=4 && count<=24)))
                        expected_mask|=1u<<lane;
                }
                assert(mask==expected_mask);
#endif
                if(!mask)continue;
                H e=HSUB(HB(y),q);
                H rv=HADD(HADD(base,HMUL(e,HFMA(HB(score_alpha),e,cross))),HMUL(HMUL(HB(p->dcpen),dv),dv));
                HST(rank+i,rv);_mm_store_ps(rankf+i,_mm256_cvtpd_ps(rv));
                if(bit)vp|=mask<<j;else vn|=mask<<j;
                if(bit)pos_rank=mask==15u?rv:blend4(mask,pos_rank,rv);else neg_rank=mask==15u?rv:blend4(mask,neg_rank,rv);
            }
            if(bracket){
                H mn=_mm256_min_pd(neg_rank,pos_rank),mx=_mm256_max_pd(neg_rank,pos_rank);
                maxmin=_mm256_max_pd(maxmin,mn);minmax=_mm256_min_pd(minmax,mx);
                /* No preferred-mask work on overlapping layers. */
            }
        }
    return (layer_masks){((uint64_t)vp<<24)|vn,maxmin,minmax};
}
static SIMD_ATTR __attribute__((always_inline)) inline int plan_avx_core(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result,double d,int internal_population,int all_population_free SPEC_PARAMS){
    const sdm7_viability *p=&pinned_p;
    enum { W=32, N=48 }; /* 24 active slots, eight alignment padding slots */
    _Alignas(64) double st[7][W]={{0}},ds[W]={0},score[W]={0};
    _Alignas(64) uint64_t bits[W]={0},upper[W]={0};
    _Alignas(32) uint32_t history[W]={0};
    history[0]=r->history & UINT64_C(0x7ffffff);history[0]|=(uint32_t)__builtin_popcount(history[0])<<27;
    _Alignas(64) double rank[N]={0},qv[W]={0};
    _Alignas(32) float rankf[N]={0};
    for(int j=0;j<7;j++)st[j][0]=s[j];
    ds[0]=d;rank_root root={s,x,dc,d};
    for(int j=0;j<7;j++){double z=0.;for(int l=j;l<7;l++)z=z+p->L[j][l]*s[l];score[0]=score[0]+z*z;}
    score[0]=p->terminal*score[0];
    uint32_t active=1,pending=0;int w=p->width;double guess=0.;
#ifdef SDM7_R5_VERIFY_RANK
    double debug_cost[W]={0};
#endif
    for(int k=0;k<horizon;k++){
#ifdef SDM7_AVX2_PLANNER
        if(cancel && atomic_load_explicit(cancel,memory_order_relaxed))return 3;
#endif
        PSTART;PCOUNT;const double input=x?x[k]:dc; H xi=HB(input),prev=HB(k?(x?x[k-1]:dc):0.);uint64_t valid=0;H maxmin=HB(-INFINITY),minmax=HB(INFINITY);int bracket=active==0xffffffu;
        const int population_required=!(all_population_free || (internal_population && k>=INTERNAL_POP_FIRST_LAYER));
#ifndef SDM7_R5_VERIFY_RANK
        double *debug_cost=NULL;
#endif
        layer_masks masks;
        if(bracket && k && !population_required)
            masks=generate_layer(st,ds,score,bits,upper,history,rank,rankf,qv,r,k,active,pending,xi,prev,1,1,0,0,s,x,dc,d,debug_cost);
        else if(bracket && k && population_required && r->samples+(uint64_t)k>=27)
            masks=generate_layer(st,ds,score,bits,upper,history,rank,rankf,qv,r,k,active,pending,xi,prev,1,1,population_required,1,s,x,dc,d,debug_cost);
        else masks=generate_layer(st,ds,score,bits,upper,history,rank,rankf,qv,r,k,active,pending,xi,prev,bracket,0,population_required,population_required && r->samples+(uint64_t)k>=27,s,x,dc,d,debug_cost);
        valid=masks.valid;maxmin=masks.maxmin;minmax=masks.minmax;
        PEND(0);if(!valid)return 2;
        int keep=k==horizon-1?1:w;
#ifdef SDM7_R5_VERIFY_RANK
        uint64_t expected=check_exact_layer(valid,keep,rank,bits,upper,(const double (*)[32])st,debug_cost,ds,input,k);
#endif
        /* A full beam with a legal child for every parent has 24 minima.
         * The largest minimum and smallest maximum bound the cutoff. */
        double lo=0.,hi=0.;
        if(bracket){
            hi=max4(maxmin);lo=min4(minmax);
            bracket=isfinite(hi)&&(((uint32_t)valid|(uint32_t)(valid>>24))&0xffffffu)==0xffffffu;
        }
        valid=certify_bounded(valid,keep,rank,rankf,bits,upper,&root,k,&guess,lo,hi,bracket);
#ifdef SDM7_R5_VERIFY_RANK
        assert(valid==expected);
#endif
        if(k==horizon-1){int i=CT(valid);*result=bits[i%24]|(k<64?((uint64_t)(i>=24)<<k):0);return 0;}
#ifdef SDM7_AVX2_PLANNER
        if(hook && k==71){
            /* Rank-selected depth-72 paths give a proposal for the first 64
             * decisions. Distinct prefixes, lowest approximate rank first.
             * The hook can only start independent speculative work. */
            uint64_t m=valid, predictions[3]; unsigned count=0;
            while(m && count<3){
                int best=CT(m); uint64_t rest=m&(m-1);
                while(rest){int i=CT(rest);rest&=rest-1;if(rank[i]<rank[best])best=i;}
                uint64_t prefix=bits[best%24];
                int duplicate=0;for(unsigned i=0;i<count;++i)duplicate|=predictions[i]==prefix;
                if(!duplicate)predictions[count++]=prefix;
                m&=~(UINT64_C(1)<<best);
            }
            hook(opaque,predictions,count);
        }
#endif
        PEND(1);
        /* Retain one selected child in each live parent slot. Only parents
         * with two selected children need copying; holes are disjoint from
         * all source parents. Copy before advancing the seven state lanes. */
        uint32_t neg=(uint32_t)valid&0xffffffu;
        uint32_t pos=(uint32_t)(valid>>24);
        uint32_t live=neg|pos,dup=neg&pos,positive=pos&~neg,holes=(~live)&0xffffffu;
        for(int h=0;h<6;h++){
            int j=4*h,i=j;unsigned m=(positive>>j)&15u;
            ST(score+j,blend4(m,LD(rank+i),LD(rank+i+24)));
        }
#ifdef SDM7_R5_VERIFY_RANK
        assert(PC(holes)>=PC(dup));
#endif
        while(dup){
            int from=CT(dup),to=CT(holes);dup&=dup-1;holes&=holes-1;
            int i=from+24;
            for(int l=0;l<7;l++)st[l][to]=st[l][from];
            bits[to]=bits[from];
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
            history[to]=history[from];
#else
            if(population_required)history[to]=history[from];
#endif
            if(k>=64)upper[to]=upper[from];
            score[to]=rank[i];ds[to]=ds[from];
            qv[to]=qv[from];
            live|=1u<<to;positive|=1u<<to;
        }
#ifdef SDM7_R5_VERIFY_RANK
        assert(PC(live)==PC(valid)&&(positive&~live)==0);
#endif
        active=live;pending=positive;
        PEND(2);
    }
    return 2;
}
/* Keep the overwhelmingly common history-free search separate from the
 * general planner. Both instantiate the same exact admission/score core. */
static SIMD_ATTR __attribute__((noinline)) int plan_no_population(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result,double d SPEC_PARAMS){
    return plan_avx_core(horizon,s,x,dc,r,result,d,1,1 SPEC_ARGS);
}
static SIMD_ATTR __attribute__((noinline)) int plan_with_population(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result,double d,int internal_population SPEC_PARAMS){
    return plan_avx_core(horizon,s,x,dc,r,result,d,internal_population,0 SPEC_ARGS);
}
/* The early-window population depends on the common input prefix and
 * root DC, not on the order of the prefix bits. Prove that every DC-
 * admitted child also satisfies the population constraint. A margin of
 * 2^-30 covers the 28 rounded input/DC sums and threshold arithmetic.
 * Out-of-domain roots and any unproved windows retain the original test. */
static inline int early_population_implied(int horizon,const double *x,double input,double d0,const sdm7_stats *r){
    if(!(fabs(d0)<=4.))return 0;
    uint32_t h=(uint32_t)r->history&UINT32_C(0x7ffffff);
    int old=__builtin_popcount(h);h<<=5;double center=d0;
    int n=horizon<28?horizon:28;
    for(int k=0;k<n;k++){
        center=center-(x?x[k]:input)-1.;
        if(r->samples+(uint64_t)k>=27){
            int lo=4-old,hi=24-old;
            int badlo=lo>0 && !(center+2.*(lo-1)<-4.-0x1p-30);
            int badhi=hi<k+1 && !(center+2.*(hi+1)>4.+0x1p-30);
            if(badlo||badhi)return 0;
        }
        old-=(int)(h>>31);h<<=1;
    }
    return 1;
}
static SIMD_ATTR int plan_avx(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result SPEC_PARAMS){
#ifdef SDM7_AVX2_PLANNER
    /* Worker entry points bypass overlap_dispatch. Apply the same trap-mask
     * gate here before any narrowing or speculative approximate arithmetic. */
    if((_mm_getcsr() & 0x1f80u)!=0x1f80u){sdm7_viability p=pinned_p;p.horizon=horizon;return viable_plan_overlap(&pinned_c,&p,s,x,dc,r,result);}
#endif
    for(int j=0;j<7;j++)if(!(fabs(s[j])<=R5_DOMAIN)){sdm7_viability p=pinned_p;p.horizon=horizon;return viable_plan_overlap(&pinned_c,&p,s,x,dc,r,result);}
    const sdm7_viability *p=&pinned_p;
    double d=0.;for(int j=0;j<7;j++)d=d+p->dc[j]*s[j];
    /* A fully internal 28-decision window starts and ends at a DC-admitted
     * state once k>=28 (the root itself is not necessarily admitted).
     * |sum y| <= 8 + 28*INPUT_MAX + 28*2^-49 < 22. Since sum y is an even
     * integer, the population is 4..24. The exact-rational certificate
     * checks the rounding allowance. If any input fails the gate, retain
     * history and the original population test throughout the plan. */
    int internal_population=1;
    if(x){for(int k=0;k<horizon;k++)if(!(fabs(x[k])<=INTERNAL_POP_INPUT_MAX)){internal_population=0;break;}}
    else internal_population=fabs(dc)<=INTERNAL_POP_INPUT_MAX;
    if(internal_population && early_population_implied(horizon,x,dc,d,r))
        return plan_no_population(horizon,s,x,dc,r,result,d SPEC_ARGS);
    return plan_with_population(horizon,s,x,dc,r,result,d,internal_population SPEC_ARGS);
}

#endif
static inline int overlap_dispatch(const sdm7_coeff *c,const sdm7_viability *p,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    /* Float narrowing may set sticky FP status flags. Do not introduce
     * narrowing exceptions in an environment with any SIMD trap unmasked;
     * use the existing exact independent-lane path in that case. */
    if(p->width==24 && (_mm_getcsr() & 0x1f80u)==0x1f80u &&
#ifdef SDM7_AVX2_PLANNER
       __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2") &&
#else
       __builtin_cpu_supports("avx") && __builtin_cpu_supports("ssse3") &&
#endif
       __builtin_cpu_supports("popcnt") && !memcmp(c,&pinned_c,sizeof(*c)) &&
       p->terminal==pinned_p.terminal && p->dcpen==pinned_p.dcpen && p->dc_cap==pinned_p.dc_cap && p->q_cap==pinned_p.q_cap && p->energy_cap==pinned_p.energy_cap &&
       !memcmp(p->L,pinned_p.L,sizeof(p->L)) && !memcmp(p->dc,pinned_p.dc,sizeof(p->dc)))
        return plan_avx(p->horizon,s,x,dc,r,result SPEC_SERIAL);
#endif
    return viable_plan_overlap(c,p,s,x,dc,r,result);
}
