#ifndef R10_OFFSET
#define R10_OFFSET 0.25
#endif
/* R6: fixed-lane survivor assignment, fused deferred advancement and
 * sibling-bounded cutoff on the unchanged R5 certified rank screen.
 * The R4 independent-lane planner remains the out-of-domain fallback.
 * Approximate potentials only determine a conservative rank partition;
 * ambiguous ranks use original binary64 arithmetic and the original total
 * order. Exact state/cost/DC/history propagation is unchanged.
 * See RANK_CERTIFICATE.md and tools/verify_lyap.py. */
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#include <string.h>
#define SIMD_ATTR __attribute__((target("avx512f,avx512dq,avx512vl,avx512vpopcntdq,bmi2,popcnt")))
typedef __m512d V;
typedef __m512i I;
#define ADD(a,b) _mm512_add_pd((a),(b))
#define SUB(a,b) _mm512_sub_pd((a),(b))
#define MUL(a,b) _mm512_mul_pd((a),(b))
#define B(x) _mm512_set1_pd((x))
#define ABS(x) _mm512_abs_pd(x)
#define LD(x) _mm512_load_pd(x)
#define ST(x,v) _mm512_store_pd((x),(v))
#define CMP(a,b,op) _mm512_cmp_pd_mask((a),(b),(op))
#define ILD(x) _mm512_load_si512(x)
#define IST(x,v) _mm512_store_si512((x),(v))
#define IB(x) _mm512_set1_epi64((long long)(x))
#define ICMP(a,b,op) _mm512_cmp_epu64_mask((a),(b),(op))
#define FIN(v) CMP(ABS(v),B(DBL_MAX),_CMP_LE_OQ)
#define PC(v) __builtin_popcountll(v)
#define CT(v) __builtin_ctzll(v)

/* A partition in the exact key order. We deliberately do not sort survivors:
 * a path has no dependency on the other paths' traversal order. */
/* Compare all six groups in parallel with an explicitly unrolled mask
 * reduction. Arrays are initialized even for skipped lanes; active masks
 * remove those lanes before partitioning. */
static SIMD_ATTR inline uint64_t ranks_lt(const double *rank,double pivot){
    V key=B(pivot);
    return (uint64_t)CMP(LD(rank),key,_CMP_LT_OQ)
      | ((uint64_t)CMP(LD(rank+8),key,_CMP_LT_OQ)<<8)
      | ((uint64_t)CMP(LD(rank+16),key,_CMP_LT_OQ)<<16)
      | ((uint64_t)CMP(LD(rank+24),key,_CMP_LT_OQ)<<24)
      | ((uint64_t)CMP(LD(rank+32),key,_CMP_LT_OQ)<<32)
      | ((uint64_t)CMP(LD(rank+40),key,_CMP_LT_OQ)<<40);
}
static SIMD_ATTR inline uint64_t ranks_eq(const double *rank,double pivot){
    V key=B(pivot);
    return (uint64_t)CMP(LD(rank),key,_CMP_EQ_OQ)
      | ((uint64_t)CMP(LD(rank+8),key,_CMP_EQ_OQ)<<8)
      | ((uint64_t)CMP(LD(rank+16),key,_CMP_EQ_OQ)<<16)
      | ((uint64_t)CMP(LD(rank+24),key,_CMP_EQ_OQ)<<24)
      | ((uint64_t)CMP(LD(rank+32),key,_CMP_EQ_OQ)<<32)
      | ((uint64_t)CMP(LD(rank+40),key,_CMP_EQ_OQ)<<40);
}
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
/* Return the population of the 27 bits immediately preceding a new bit.
 * The two words encode the earliest path sample at bit zero. At shallow
 * depths, complete the window using the committed history. */
static SIMD_ATTR inline I preceding_population(I low,I high,uint32_t history,int k){
    if(k<27){unsigned old=__builtin_popcount(history&((1u<<(27-k))-1u));return _mm512_add_epi64(_mm512_popcnt_epi64(low),IB(old));}
    if(k<64)return _mm512_popcnt_epi64(_mm512_srl_epi64(low,_mm_cvtsi32_si128(k-27)));
    if(k<91)return _mm512_popcnt_epi64(_mm512_or_si512(_mm512_srl_epi64(low,_mm_cvtsi32_si128(k-27)),_mm512_sll_epi64(high,_mm_cvtsi32_si128(91-k))));
    return _mm512_popcnt_epi64(_mm512_srl_epi64(high,_mm_cvtsi32_si128(k-91)));
}
static SIMD_ATTR inline uint64_t packed_indices(unsigned mask){
    return _pext_u64(UINT64_C(0xfedcba9876543210),_pdep_u64(mask,UINT64_C(0x1111111111111111))*15u);
}
static SIMD_ATTR inline I index_vector(uint64_t packed,int start){
    return _mm512_cvtepu8_epi64(_mm_cvtsi64_si128((long long)_pdep_u64(packed>>(4*start),UINT64_C(0x0f0f0f0f0f0f0f0f))));
}
static SIMD_ATTR int viable_plan_r4(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
    const sdm7_coeff *c=&pinned_c; const sdm7_viability *p=&pinned_p;
    enum { W=32, N=48 }; /* eight padding lanes for overlapping full stores */
    _Alignas(64) double st[7][W]={{0}},acc[W]={0},ds[W]={0};
    _Alignas(64) uint64_t bits[W]={0},upper[W]={0};
    _Alignas(64) double child[7][N]={{0}},cost[N]={0},rank[N]={0},dval[N]={0};
    _Alignas(64) uint64_t cbits[N]={0},cup[N]={0};
    double d=0.;for(int j=0;j<7;j++){st[j][0]=s[j];d=d+p->dc[j]*s[j];}
    ds[0]=d;
    int n=1,w=p->width;double guess=0.;
    for(int k=0;k<horizon;k++){
        PSTART;PCOUNT;const double input=x?x[k]:dc; V xi=B(input);uint64_t valid=0;
        int ng=(n+7)/8;
        for(int g=0;g<ng;g++){
            const int j=8*g;__mmask8 parent=(__mmask8)(n-j>=8?255u:(1u<<(n-j))-1u);
            V a=LD(st[0]+j),b=LD(st[1]+j),cc=LD(st[2]+j),dd=LD(st[3]+j),ee=LD(st[4]+j),f=LD(st[5]+j),gg=LD(st[6]+j);
            V q=ADD(xi,ADD(ADD(ADD(a,b),dd),f));
            parent&=CMP(ABS(q),B(p->q_cap),_CMP_LE_OQ);
            if(!parent)continue;
            V ac=LD(acc+j),dc0=LD(ds+j);
            I low=ILD(bits+j),high=k>=64?ILD(upper+j):_mm512_setzero_si512();
            /* Path code is oldest-first in the low bits. Before adding this
             * child, count the 27 immediately preceding bits. */
            I pop=preceding_population(low,high,r->history,k);
            for(int bit=0;bit<2;bit++){
                int i=8*(2*g+bit);double y=bit?1.:-1.;
                __mmask8 mask=parent;
                if(r->samples+(uint64_t)k>=27){mask&=ICMP(pop,IB(4-bit),_MM_CMPINT_GE)&ICMP(pop,IB(24-bit),_MM_CMPINT_LE);}
                V dv=ADD(dc0,SUB(B(y),xi));
                if(p->dc_cap>0.)mask&=CMP(ABS(dv),B(p->dc_cap),_CMP_LE_OQ);
                if(!mask)continue;
                V e=SUB(B(y),q),u=e,v=ADD(u,a);
                V t0=SUB(MUL(B(c->c[0][0]),u),MUL(B(c->c[0][2]),v));u=v;
                v=ADD(u,b);V t1=ADD(SUB(MUL(B(c->c[1][0]),u),MUL(B(c->c[1][2]),v)),cc);V t2=SUB(MUL(B(c->c[1][1]),u),MUL(B(c->c[1][3]),v));u=v;
                v=ADD(u,dd);V t3=ADD(SUB(MUL(B(c->c[2][0]),u),MUL(B(c->c[2][2]),v)),ee);V t4=SUB(MUL(B(c->c[2][1]),u),MUL(B(c->c[2][3]),v));u=v;
                v=ADD(u,f);V t5=ADD(SUB(MUL(B(c->c[3][0]),u),MUL(B(c->c[3][2]),v)),gg);V t6=SUB(MUL(B(c->c[3][1]),u),MUL(B(c->c[3][3]),v));
                V cv=ADD(ac,ADD(MUL(e,e),MUL(MUL(B(p->dcpen),dv),dv)));
                /* Left-associated sums. The first +0 is redundant: a difference
                 * in zero sign is erased by squaring. No other reassociation. */
#define T(J,M,v) MUL(B(p->L[J][M]),v)
#define S1(a) (a) /* only dot/energy initial zero; sign of zero is erased by squaring */
#define S2(a,b) ADD(S1(a),b)
#define S3(a,b,c) ADD(S2(a,b),c)
#define S4(a,b,c,d) ADD(S3(a,b,c),d)
#define S5(a,b,c,d,e) ADD(S4(a,b,c,d),e)
#define S6(a,b,c,d,e,f) ADD(S5(a,b,c,d,e),f)
#define S7(a,b,c,d,e,f,g) ADD(S6(a,b,c,d,e,f),g)
                V z0=S7(T(0,0,t0),T(0,1,t1),T(0,2,t2),T(0,3,t3),T(0,4,t4),T(0,5,t5),T(0,6,t6));
                V z1=S6(T(1,1,t1),T(1,2,t2),T(1,3,t3),T(1,4,t4),T(1,5,t5),T(1,6,t6));
                V z2=S5(T(2,2,t2),T(2,3,t3),T(2,4,t4),T(2,5,t5),T(2,6,t6));
                V z3=S4(T(3,3,t3),T(3,4,t4),T(3,5,t5),T(3,6,t6));
                V z4=S3(T(4,4,t4),T(4,5,t5),T(4,6,t6));
                V z5=S2(T(5,5,t5),T(5,6,t6));V z6=S1(T(6,6,t6));
                V energy=S7(MUL(z0,z0),MUL(z1,z1),MUL(z2,z2),MUL(z3,z3),MUL(z4,z4),MUL(z5,z5),MUL(z6,z6));
                V rv=ADD(cv,MUL(B(p->terminal),energy));
                mask&=FIN(energy)&FIN(rv);if(p->energy_cap>0.)mask&=CMP(energy,B(p->energy_cap),_CMP_LE_OQ);
                if(!mask)continue;
                ST(child[0]+i,t0);ST(child[1]+i,t1);ST(child[2]+i,t2);ST(child[3]+i,t3);ST(child[4]+i,t4);ST(child[5]+i,t5);ST(child[6]+i,t6);
                ST(cost+i,cv);ST(dval+i,dv);ST(rank+i,rv);
                IST(cbits+i,k<64?_mm512_or_si512(low,IB((uint64_t)bit<<k)):low);
                if(k>=64)IST(cup+i,_mm512_or_si512(high,IB((uint64_t)bit<<(k-64))));
                valid|=(uint64_t)mask<<i;
            }
        }
        PEND(0);if(!valid)return 2;
        if(k==horizon-1){int best=CT(valid);uint64_t m=valid&(valid-1);while(m){int i=CT(m);m&=m-1;if(rank[i]<rank[best]||(rank[i]==rank[best]&&(cup[i]<cup[best]||(cup[i]==cup[best]&&cbits[i]<cbits[best]))))best=i;}*result=cbits[best];return 0;}
        valid=select_mask(valid,w,rank,cup,cbits,2*ng,&guess);PEND(1);
        /* Compact each sibling pair as a 16-lane group. PDEP expands the
         * selection mask to nibbles, PEXT packs the actual source indices.
         * Full overlapping stores are safe with eight padding lanes. */
        n=0;
        for(int g=0;g<ng;g++){
            unsigned m=(unsigned)(valid>>(16*g))&0xffffu;if(!m)continue;int i=16*g;
            uint64_t packed=packed_indices(m);
            int count=PC(m);
            for(int j=0;j<count;j+=8){I ix=index_vector(packed,j);
                for(int l=0;l<7;l++)_mm512_storeu_pd(st[l]+n+j,_mm512_permutex2var_pd(LD(child[l]+i),ix,LD(child[l]+i+8)));
                _mm512_storeu_pd(acc+n+j,_mm512_permutex2var_pd(LD(cost+i),ix,LD(cost+i+8)));
                _mm512_storeu_pd(ds+n+j,_mm512_permutex2var_pd(LD(dval+i),ix,LD(dval+i+8)));
                _mm512_storeu_si512(bits+n+j,_mm512_permutex2var_epi64(ILD(cbits+i),ix,ILD(cbits+i+8)));
                if(k>=64)_mm512_storeu_si512(upper+n+j,_mm512_permutex2var_epi64(ILD(cup+i),ix,ILD(cup+i+8)));
            }
            n+=count;
        }
        PEND(2);
    }
    return 2;
}
#include "rank_lyap.inc"
#define R5_DOMAIN 0x1p+2
#if defined(SDM7_R5_VERIFY_RANK) || defined(SDM7_R6_VERIFY_LANES)
#include <assert.h>
#endif
/* Original scalar state advancement and rank for a lane whose ordering is uncertain. */
static inline double exact_parent_rank(const double st[7][32],const double *cost,double input,int i){
    int parent=(i/16)*8+i%8,y=(i&8)?1:-1;double t[7],q,e;
    for(int j=0;j<7;j++)t[j]=st[j][parent];
    advance(&pinned_c,t,quantizer_input(t,input),y,&q,&e);
    double energy=0.;for(int j=0;j<7;j++){double z=0.;for(int l=j;l<7;l++)z=z+pinned_p.L[j][l]*t[l];energy=energy+z*z;}
    return cost[i]+pinned_p.terminal*energy;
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
        if(total<=8){
            _Alignas(64) double v[8]={INFINITY,INFINITY,INFINITY,INFINITY,INFINITY,INFINITY,INFINITY,INFINITY};int n=0;uint64_t m=active;
            while(m){v[n++]=rank[CT(m)];m&=m-1;}
            V z=LD(v),p;
#define CS(ix,mask) do{p=_mm512_permutexvar_pd(ix,z);z=_mm512_mask_blend_pd(mask,_mm512_min_pd(z,p),_mm512_max_pd(z,p));}while(0)
            CS(_mm512_setr_epi64(1,0,3,2,5,4,7,6),0x66);
            CS(_mm512_setr_epi64(2,3,0,1,6,7,4,5),0x3c);
            CS(_mm512_setr_epi64(1,0,3,2,5,4,7,6),0x5a);
            CS(_mm512_setr_epi64(4,5,6,7,0,1,2,3),0xf0);
            CS(_mm512_setr_epi64(2,3,0,1,6,7,4,5),0xcc);
            CS(_mm512_setr_epi64(1,0,3,2,5,4,7,6),0xaa);
#undef CS
            ST(v,z);return v[w-1];
        }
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
#define R5_EPS 0x1p-14 /* verified by tools/verify_lyap.py */
/* A pivot has at most w approximate keys strictly below it and at least w
 * at or below it. A key more than 2E below/above cannot cross that boundary
 * in the exact total order. The verified margin also covers threshold
 * rounding. Only keys in the unresolved band need exact evaluation. */
static SIMD_ATTR __attribute__((unused)) inline uint64_t certify_select(uint64_t valid,int w,double *rank,const uint64_t *bits,const uint64_t *upper,const double st[7][32],const double *cost,double input,int k,double *guess){
    if(PC(valid)<=w)return valid;
    double pivot=cutoff_pivot(valid,w,rank,*guess);*guess=pivot;
    uint64_t sure=valid&ranks_lt(rank,pivot-R5_EPS),maybe=valid&ranks_lt(rank,pivot+R5_EPS);
    uint64_t band=maybe&~sure;int left=w-PC(sure);
    if(left==0)return sure;
    if(left==PC(band))return maybe;
    uint64_t hi[48],lo[48];uint64_t m=band;while(m){int i=CT(m);m&=m-1;rank[i]=exact_parent_rank(st,cost,input,i);int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;}
    double unused=0.;return sure|select_mask(band,left,rank,hi,lo,6,&unused);
}
static SIMD_ATTR inline uint64_t ranks_le(const double *rank,double pivot){V key=B(pivot);return (uint64_t)CMP(LD(rank),key,_CMP_LE_OQ)|((uint64_t)CMP(LD(rank+8),key,_CMP_LE_OQ)<<8)|((uint64_t)CMP(LD(rank+16),key,_CMP_LE_OQ)<<16)|((uint64_t)CMP(LD(rank+24),key,_CMP_LE_OQ)<<24)|((uint64_t)CMP(LD(rank+32),key,_CMP_LE_OQ)<<32)|((uint64_t)CMP(LD(rank+40),key,_CMP_LE_OQ)<<40);}
static SIMD_ATTR inline uint64_t certify_bounded(uint64_t valid,int w,double *rank,const uint64_t *bits,const uint64_t *upper,const double st[7][32],const double *cost,double input,int k,double *guess,double lower,double upper_bound,uint64_t preferred,int bracket){
    if(PC(valid)<=w)return valid;
    double pivot;
    if(bracket && w==24){
        if(upper_bound<lower){
            if(lower-upper_bound>R5_EPS){*guess=isfinite(lower)?upper_bound+(lower-upper_bound)*.5:upper_bound;return preferred;}
            pivot=upper_bound;
        }else{
            uint64_t below=valid&ranks_lt(rank,lower);int n=PC(below);
            if(n==w)pivot=lower;
            else{uint64_t high=valid&ranks_le(rank,upper_bound);uint64_t active=high&~below;
                pivot=cutoff_pivot(active,w-n,rank,(lower+upper_bound)*.5-.25);
            }
        }
    }else pivot=cutoff_pivot(valid,w,rank,*guess);
    *guess=pivot;
    uint64_t sure=valid&ranks_lt(rank,pivot-R5_EPS),maybe=valid&ranks_lt(rank,pivot+R5_EPS);
    uint64_t band=maybe&~sure;int left=w-PC(sure);
    if(left==0)return sure;
    if(left==PC(band))return maybe;
    uint64_t hi[48],lo[48];uint64_t m=band;while(m){int i=CT(m);m&=m-1;rank[i]=exact_parent_rank(st,cost,input,i);int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;}
    double unused=0.;return sure|select_mask(band,left,rank,hi,lo,6,&unused);
}
#include "rank_direct.inc"
#ifndef R12_EPS
#define R12_EPS 0x1p-16
#endif
#ifdef R12_REPAIR_COUNTS
static _Thread_local uint64_t r12_repair_counts[2];
void sdm7_r12_repair_counts(uint64_t *out){memcpy(out,r12_repair_counts,sizeof(r12_repair_counts));}
#define R12_REPAIR(i) (++r12_repair_counts[i])
#else
#define R12_REPAIR(i) ((void)0)
#endif
static inline double r12_replay_rank(const double *root,const double *x,double dc,double d0,uint64_t lo,uint64_t hi,int k){
    double st[7];memcpy(st,root,sizeof(st));double acc=0.,d=d0;
    for(int j=0;j<=k;j++){
        double input=x?x[j]:dc;int y=((j<64?lo>>j:hi>>(j-64))&1u)?1:-1;
        double q=quantizer_input(st,input),e;advance(&pinned_c,st,q,y,&q,&e);
        d=d+((double)y-input);acc=acc+(e*e+(pinned_p.dcpen*d)*d);
    }
    double energy=0.;for(int j=0;j<7;j++){double z=0.;for(int l=j;l<7;l++)z=z+pinned_p.L[j][l]*st[l];energy=energy+z*z;}
    return acc+pinned_p.terminal*energy;
}
static SIMD_ATTR inline uint64_t r12_certify_bounded(uint64_t valid,int w,double *rank,const uint64_t *bits,const uint64_t *upper,const double *root,const double *x,double dc,double d0,int k,double *guess,double lower,double upper_bound,uint64_t preferred,int bracket){
    if(PC(valid)<=w)return valid;
    double pivot;
    if(bracket && w==24){
        if(upper_bound<lower){
            if(lower-upper_bound>R12_EPS){*guess=isfinite(lower)?upper_bound+(lower-upper_bound)*.5:upper_bound;return preferred;}
            pivot=upper_bound;
        }else{
            uint64_t below=valid&ranks_lt(rank,lower);int n=PC(below);
            if(n==w)pivot=lower;
            else{uint64_t high=valid&ranks_le(rank,upper_bound);uint64_t active=high&~below;
                pivot=cutoff_pivot(active,w-n,rank,(lower+upper_bound)*.5-.25);
            }
        }
    }else pivot=cutoff_pivot(valid,w,rank,*guess);
    *guess=pivot;
    uint64_t sure=valid&ranks_lt(rank,pivot-R12_EPS),maybe=valid&ranks_lt(rank,pivot+R12_EPS);
    uint64_t band=maybe&~sure;int left=w-PC(sure);
    if(left==0)return sure;
    if(left==PC(band))return maybe;
    _Alignas(64) double exact[48]={0};uint64_t hi[48],lo[48];uint64_t m=band;while(m){int i=CT(m);m&=m-1;int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;exact[i]=r12_replay_rank(root,x,dc,d0,lo[i],hi[i],k);R12_REPAIR(1);}
    double unused=0.;return sure|select_mask(band,left,exact,hi,lo,6,&unused);
}
#ifdef SDM7_R5_VERIFY_RANK
/* Debug-only independent scalar exact selection on every explored layer.
 * Never compiled into the timed or soak libraries. */
static uint64_t check_exact_layer(uint64_t valid,int w,const double *rank,const uint64_t *bits,const uint64_t *upper,const double st[7][32],const double *cost,double input,int k){
    int order[48],n=0;double rr[48];uint64_t hi[48],lo[48];
    uint64_t m=valid;while(m){int i=CT(m);m&=m-1;rr[i]=exact_parent_rank(st,cost,input,i);assert(isfinite(rr[i])&&fabs(rr[i]-rank[i])<=R12_EPS/2);
        int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;
        int pos=n;while(pos){int q=order[pos-1];if(rr[q]<rr[i]||(rr[q]==rr[i]&&(hi[q]<hi[i]||(hi[q]==hi[i]&&lo[q]<=lo[i]))))break;order[pos]=q;pos--;}order[pos]=i;n++;
    }
    uint64_t selected=0;for(int j=0;j<n&&j<w;j++)selected|=UINT64_C(1)<<order[j];return selected;
}
#endif
#define FMA(a,b,c) _mm512_fmadd_pd((a),(b),(c))
static SIMD_ATTR __attribute__((unused)) inline void advance_lanes(V a,V b,V cc,V dd,V ee,V f,V gg,V e,double *t0,double *t1,double *t2,double *t3,double *t4,double *t5,double *t6){
    const sdm7_coeff *c=&pinned_c;
    V u=e,v=ADD(u,a);_mm512_storeu_pd(t0,SUB(MUL(B(c->c[0][0]),u),MUL(B(c->c[0][2]),v)));u=v;
    v=ADD(u,b);_mm512_storeu_pd(t1,ADD(SUB(MUL(B(c->c[1][0]),u),MUL(B(c->c[1][2]),v)),cc));_mm512_storeu_pd(t2,SUB(MUL(B(c->c[1][1]),u),MUL(B(c->c[1][3]),v)));u=v;
    v=ADD(u,dd);_mm512_storeu_pd(t3,ADD(SUB(MUL(B(c->c[2][0]),u),MUL(B(c->c[2][2]),v)),ee));_mm512_storeu_pd(t4,SUB(MUL(B(c->c[2][1]),u),MUL(B(c->c[2][3]),v)));u=v;
    v=ADD(u,f);_mm512_storeu_pd(t5,ADD(SUB(MUL(B(c->c[3][0]),u),MUL(B(c->c[3][2]),v)),gg));_mm512_storeu_pd(t6,SUB(MUL(B(c->c[3][1]),u),MUL(B(c->c[3][3]),v)));
}

#ifdef SDM7_R6_VERIFY_LANES
/* Test-only: independently reconstruct a complete prefix using scalar
 * reference arithmetic. This catches stale slot, path-code, metadata and
 * pending-advance defects even if they do not alter the final winner. */
static void verify_fixed_lane(const double *root,const double *x,double dc,double d0,int k,uint64_t low,uint64_t high,const double st[7][32],const double *acc,const double *ds,int lane){
    double v[7];memcpy(v,root,sizeof(v));double cost=0.,d=d0;
    for(int j=0;j<k;j++){
        double input=x?x[j]:dc;int y=((j<64?low>>j:high>>(j-64))&1u)?1:-1;
        double q=quantizer_input(v,input),e;advance(&pinned_c,v,q,y,&q,&e);
        d=d+((double)y-input);cost=cost+(e*e+(pinned_p.dcpen*d)*d);
    }
    for(int j=0;j<7;j++)assert(memcmp(v+j,st[j]+lane,sizeof(double))==0);
    assert(memcmp(&cost,acc+lane,sizeof(double))==0);
    assert(memcmp(&d,ds+lane,sizeof(double))==0);
}
#endif
static SIMD_ATTR __attribute__((unused)) int viable_plan_simd(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
    for(int j=0;j<7;j++)if(!(fabs(s[j])<=R5_DOMAIN))return viable_plan_r4(horizon,s,x,dc,r,result);
    const sdm7_viability *p=&pinned_p;
    enum { W=32, N=48 }; /* 24 active slots, eight alignment padding slots */
    _Alignas(64) double st[7][W]={{0}},acc[W]={0},ds[W]={0},ep[W]={0};
    _Alignas(64) uint64_t bits[W]={0},upper[W]={0};
    _Alignas(64) double cost[N]={0},rank[N]={0},dval[N]={0},echild[N]={0},qv[W]={0};
    double d=0.;for(int j=0;j<7;j++){st[j][0]=s[j];d=d+p->dc[j]*s[j];}
    ds[0]=d;
    for(int j=0;j<7;j++){double z=0.;for(int l=j;l<7;l++)z=z+p->L[j][l]*s[l];ep[0]=ep[0]+z*z;}
    uint32_t active=1,pending=0;int w=p->width;double guess=0.;
    for(int k=0;k<horizon;k++){
        PSTART;PCOUNT;const double input=x?x[k]:dc; V xi=B(input);uint64_t valid=0,preferred=0;V maxmin=B(-INFINITY),minmax=B(INFINITY);int bracket=active==0xffffffu;
        for(int g=0;g<3;g++){
            const int j=8*g;__mmask8 parent=(__mmask8)(active>>j);if(!parent)continue;
            V a=LD(st[0]+j),b=LD(st[1]+j),cc=LD(st[2]+j),dd=LD(st[3]+j),ee=LD(st[4]+j),f=LD(st[5]+j),gg=LD(st[6]+j);
            /* Consume the prior selection exactly once, then reuse the
             * resulting registers for current-layer child evaluation. */
            if(k){
                __mmask8 posmask=(__mmask8)(pending>>j);
                V y=_mm512_mask_blend_pd(posmask,B(-1.),B(1.)),u=SUB(y,LD(qv+j)),v=ADD(u,a);
                const sdm7_coeff *c=&pinned_c;
                a=SUB(MUL(B(c->c[0][0]),u),MUL(B(c->c[0][2]),v));u=v;
                v=ADD(u,b);b=ADD(SUB(MUL(B(c->c[1][0]),u),MUL(B(c->c[1][2]),v)),cc);cc=SUB(MUL(B(c->c[1][1]),u),MUL(B(c->c[1][3]),v));u=v;
                v=ADD(u,dd);dd=ADD(SUB(MUL(B(c->c[2][0]),u),MUL(B(c->c[2][2]),v)),ee);ee=SUB(MUL(B(c->c[2][1]),u),MUL(B(c->c[2][3]),v));u=v;
                v=ADD(u,f);f=ADD(SUB(MUL(B(c->c[3][0]),u),MUL(B(c->c[3][2]),v)),gg);gg=SUB(MUL(B(c->c[3][1]),u),MUL(B(c->c[3][3]),v));
                ST(st[0]+j,a);ST(st[1]+j,b);ST(st[2]+j,cc);ST(st[3]+j,dd);ST(st[4]+j,ee);ST(st[5]+j,f);ST(st[6]+j,gg);
                if(k<=64){I lo=ILD(bits+j);IST(bits+j,_mm512_mask_or_epi64(lo,posmask,lo,IB(UINT64_C(1)<<(k-1))));}
                else{I hi=ILD(upper+j);IST(upper+j,_mm512_mask_or_epi64(hi,posmask,hi,IB(UINT64_C(1)<<(k-65))));}
            }
#ifdef SDM7_R6_VERIFY_LANES
            for(unsigned m=(unsigned)parent;m;m&=m-1){int lane=j+__builtin_ctz(m);verify_fixed_lane(s,x,dc,d,k,bits[lane],upper[lane],st,acc,ds,lane);}
#endif
            V cs=ADD(ADD(ADD(a,b),dd),f),q=ADD(xi,cs);ST(qv+j,q);
            parent&=CMP(ABS(q),B(p->q_cap),_CMP_LE_OQ);
            if(!parent)continue;
            V ac=LD(acc+j),dc0=LD(ds+j);
            I low=ILD(bits+j),high=k>=64?ILD(upper+j):_mm512_setzero_si512();
            /* Path code is oldest-first in the low bits. Before adding this
             * child, count the 27 immediately preceding bits. */
            I pop=preceding_population(low,high,r->history,k);
            V cross=FMA(B(lyap_cross[6]),gg,FMA(B(lyap_cross[5]),f,FMA(B(lyap_cross[4]),ee,FMA(B(lyap_cross[3]),dd,FMA(B(lyap_cross[2]),cc,FMA(B(lyap_cross[1]),b,MUL(B(lyap_cross[0]),a)))))));
            V energy=SUB(LD(ep+j),MUL(cs,cs));
            V neg_rank=B(INFINITY),pos_rank=B(INFINITY);
            for(int bit=0;bit<2;bit++){
                int i=8*(2*g+bit);double y=bit?1.:-1.;
                __mmask8 mask=parent;
                if(r->samples+(uint64_t)k>=27){mask&=ICMP(pop,IB(4-bit),_MM_CMPINT_GE)&ICMP(pop,IB(24-bit),_MM_CMPINT_LE);}
                V dv=ADD(dc0,SUB(B(y),xi));
                mask&=CMP(ABS(dv),B(p->dc_cap),_CMP_LE_OQ);
                if(!mask)continue;
                V e=SUB(B(y),q),cv=ADD(ac,ADD(MUL(e,e),MUL(MUL(B(p->dcpen),dv),dv)));
                V en=FMA(e,FMA(B(lyap_norm),e,cross),energy);
                V rv=FMA(B(p->terminal),en,cv);
                ST(echild+i,en);
                ST(cost+i,cv);ST(dval+i,dv);ST(rank+i,rv);
                valid|=(uint64_t)mask<<i;
                if(bit)pos_rank=_mm512_mask_mov_pd(pos_rank,mask,rv);else neg_rank=_mm512_mask_mov_pd(neg_rank,mask,rv);
            }
            if(bracket){
                V mn=_mm512_min_pd(neg_rank,pos_rank),mx=_mm512_max_pd(neg_rank,pos_rank);
                maxmin=_mm512_max_pd(maxmin,mn);minmax=_mm512_min_pd(minmax,mx);
                unsigned pos=CMP(pos_rank,neg_rank,_CMP_LT_OQ);
                preferred|=((uint64_t)(pos^255u)<<(16*g))|((uint64_t)pos<<(16*g+8));
            }
        }
        PEND(0);if(!valid)return 2;
        int keep=k==horizon-1?1:w;
#ifdef SDM7_R5_VERIFY_RANK
        uint64_t expected=check_exact_layer(valid,keep,rank,bits,upper,st,cost,input,k);
#endif
        /* A full beam with a legal child for every parent has 24 minima.
         * The largest minimum and smallest maximum bound the cutoff. */
        double lo=0.,hi=0.;if(bracket){hi=_mm512_reduce_max_pd(maxmin);lo=_mm512_reduce_min_pd(minmax);bracket=isfinite(hi)&&PC(preferred)==24&&((preferred&valid)==preferred);}
        valid=certify_bounded(valid,keep,rank,bits,upper,st,cost,input,k,&guess,lo,hi,preferred,bracket);
#ifdef SDM7_R5_VERIFY_RANK
        assert(valid==expected);
#endif
        if(k==horizon-1){int i=CT(valid);*result=bits[(i/16)*8+i%8]|(k<64?((uint64_t)((i&8)!=0)<<k):0);return 0;}
        PEND(1);
        /* Retain one selected child in each live parent slot. Only parents
         * with two selected children need copying; holes are disjoint from
         * all source parents. Copy before advancing the seven state lanes. */
        uint32_t neg=(uint32_t)_pext_u64(valid,UINT64_C(0x00ff00ff00ff));
        uint32_t pos=(uint32_t)_pext_u64(valid,UINT64_C(0xff00ff00ff00));
        uint32_t live=neg|pos,dup=neg&pos,positive=pos&~neg,holes=(~live)&0xffffffu;
        for(int g=0;g<3;g++){
            int j=8*g,i=16*g;__mmask8 m=(__mmask8)(positive>>j);
            ST(ep+j,_mm512_mask_blend_pd(m,LD(echild+i),LD(echild+i+8)));
            ST(acc+j,_mm512_mask_blend_pd(m,LD(cost+i),LD(cost+i+8)));
            ST(ds+j,_mm512_mask_blend_pd(m,LD(dval+i),LD(dval+i+8)));
        }
#ifdef SDM7_R5_VERIFY_RANK
        assert(PC(holes)>=PC(dup));
#endif
        while(dup){
            int from=__builtin_ctz(dup),to=__builtin_ctz(holes);dup&=dup-1;holes&=holes-1;
            int i=(from/8)*16+8+from%8;
            for(int l=0;l<7;l++)st[l][to]=st[l][from];
            bits[to]=bits[from];if(k>=64)upper[to]=upper[from];
            ep[to]=echild[i];acc[to]=cost[i];ds[to]=dval[i];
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
typedef struct {uint64_t prefix;double best;int count;} r8_prediction;
static inline int r8_predict(uint64_t valid,const double *rank,const uint64_t *bits,int k,uint64_t out[3],int plurality){
    if(k==63){
        int n=0;double best[3]={INFINITY,INFINITY,INFINITY};
        while(valid){int i=CT(valid);valid&=valid-1;double v=rank[i];int pos=n<3?n:2;
            if(n==3&&v>=best[2])continue;
            while(pos&&v<best[pos-1]){best[pos]=best[pos-1];out[pos]=out[pos-1];pos--;}
            best[pos]=v;out[pos]=bits[(i/16)*8+i%8]|((uint64_t)((i&8)!=0)<<63);if(n<3)n++;
        }
        return n;
    }
    r8_prediction a[24];int n=0;
    while(valid){int i=CT(valid);valid&=valid-1;int j=(i/16)*8+i%8;uint64_t prefix=bits[j]|(k==63?((uint64_t)((i&8)!=0)<<63):0);
        int h=0;while(h<n&&a[h].prefix!=prefix)h++;
        if(h==n){a[n++]=(r8_prediction){prefix,rank[i],1};}else{a[h].count++;if(rank[i]<a[h].best)a[h].best=rank[i];}
    }
    int m=n<3?n:3;for(int i=0;i<m;i++){int best=i;for(int j=i+1;j<n;j++){
        if(plurality?((a[j].count>a[best].count)||(a[j].count==a[best].count&&a[j].best<a[best].best)):(a[j].best-.25*a[j].count<a[best].best-.25*a[best].count))best=j;
    }r8_prediction tmp=a[best];a[best]=a[i];a[i]=tmp;out[i]=a[i].prefix;}
    return m;
}
#include <stdatomic.h>
/* Exactly the R6 lane data, frozen between layers. Each worker owns one
 * context; the coordinator transfers ownership only after a release/acquire
 * completion handshake. No speculative result is committed directly. */
typedef struct {
    _Alignas(64) double st[7][32],acc[32],ds[32],ep[32];
    _Alignas(64) uint64_t bits[32],upper[32];
    _Alignas(64) double cost[48],rank[48],dval[48],echild[48],qv[32],ev[32];
    double d,guess;uint32_t active,pending;int k,np;
    uint64_t pred[3];
    _Alignas(64) double root63[7][32];
    _Alignas(64) uint64_t prefix63[32];
    uint32_t active63;
} r9_frontier;
static int r9_init(r9_frontier *ctx,const double s[7]){
    for(int j=0;j<7;j++)if(!(fabs(s[j])<=R5_DOMAIN))return 5;
    memset(ctx,0,sizeof(*ctx));const sdm7_viability *p=&pinned_p;
    for(int j=0;j<7;j++){ctx->st[j][0]=s[j];ctx->d=ctx->d+p->dc[j]*s[j];}
    ctx->ds[0]=ctx->d;
    for(int j=0;j<7;j++){double z=0.;for(int l=j;l<7;l++)z=z+p->L[j][l]*s[l];ctx->ep[0]=ctx->ep[0]+z*z;}
    ctx->ep[0]*=p->terminal;ctx->active=1;return 0;
}
static SIMD_ATTR __attribute__((unused)) inline uint64_t r10_known_partition(uint64_t valid,uint64_t below,int w,double *rank,const uint64_t *bits,const uint64_t *upper,const double st[7][32],const double *cost,double input,int k,double *guess,double predicted){
    int n=PC(below),total=PC(valid);if(total<=w)return valid;
    double pivot;
    if(n==w)pivot=predicted;
    else if(n==w+1||n==w-1){
        uint64_t m=n>w?below:valid&~below;
        V v=B(n>w?-INFINITY:INFINITY);for(int g=0;g<6;g++){
            V z=LD(rank+8*g);__mmask8 mask=(__mmask8)(m>>(8*g));
            if(n>w)v=_mm512_mask_max_pd(v,mask,v,z);else v=_mm512_mask_min_pd(v,mask,v,z);
        }
        pivot=n>w?_mm512_reduce_max_pd(v):_mm512_reduce_min_pd(v);
    }else if(n>w)pivot=cutoff_pivot(below,w,rank,0.);
    else pivot=cutoff_pivot(valid&~below,w-n,rank,0.);
    *guess=pivot;
    uint64_t sure=valid&ranks_lt(rank,pivot-R5_EPS),maybe=valid&ranks_lt(rank,pivot+R5_EPS),band=maybe&~sure;int left=w-PC(sure);
    if(!left)return sure;if(left==PC(band))return maybe;
    uint64_t hi[48],lo[48];for(uint64_t m=band;m;m&=m-1){int i=CT(m);rank[i]=exact_parent_rank(st,cost,input,i);int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;}
    double unused=0.;return sure|select_mask(band,left,rank,hi,lo,6,&unused);
}
static SIMD_ATTR inline uint64_t r12_r10_known_partition(uint64_t valid,uint64_t below,int w,double *rank,const uint64_t *bits,const uint64_t *upper,const double *root,const double *x,double dc,double d0,int k,double *guess,double predicted){
    int n=PC(below),total=PC(valid);if(total<=w)return valid;
    double pivot;
    if(n==w)pivot=predicted;
    else if(n==w+1||n==w-1){
        uint64_t m=n>w?below:valid&~below;
        V v=B(n>w?-INFINITY:INFINITY);for(int g=0;g<6;g++){
            V z=LD(rank+8*g);__mmask8 mask=(__mmask8)(m>>(8*g));
            if(n>w)v=_mm512_mask_max_pd(v,mask,v,z);else v=_mm512_mask_min_pd(v,mask,v,z);
        }
        pivot=n>w?_mm512_reduce_max_pd(v):_mm512_reduce_min_pd(v);
    }else if(n>w)pivot=cutoff_pivot(below,w,rank,0.);
    else pivot=cutoff_pivot(valid&~below,w-n,rank,0.);
    *guess=pivot;
    uint64_t sure=valid&ranks_lt(rank,pivot-R12_EPS),maybe=valid&ranks_lt(rank,pivot+R12_EPS),band=maybe&~sure;int left=w-PC(sure);
    if(!left)return sure;if(left==PC(band))return maybe;
    _Alignas(64) double exact[48]={0};uint64_t hi[48],lo[48];for(uint64_t m=band;m;m&=m-1){int i=CT(m);int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;exact[i]=r12_replay_rank(root,x,dc,d0,lo[i],hi[i],k);R12_REPAIR(1);}
    double unused=0.;return sure|select_mask(band,left,exact,hi,lo,6,&unused);
}
static SIMD_ATTR int r9_layers(r9_frontier *restrict ctx,int horizon,int end,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result,int launch_depth,int plurality,const _Atomic int *cancel,const _Atomic int *handoff){
    (void)s;const sdm7_viability *p=&pinned_p;
    double (*st)[32]=ctx->st,*ds=ctx->ds,*ep=ctx->ep;
    uint64_t *bits=ctx->bits,*upper=ctx->upper;
    double *rank=ctx->rank,*qv=ctx->qv;_Alignas(64) double dnv[32]={0},dpv[32]={0};double *ev=ctx->ev;
    double d=ctx->d,guess=ctx->guess; (void)d;
    uint32_t active=ctx->active,pending=ctx->pending;int w=p->width;
    for(int k=ctx->k;k<end;k++){
        if(cancel&&(k&3)==0){
            if(atomic_load_explicit(cancel,memory_order_acquire))return 3;
            if(atomic_load_explicit(handoff,memory_order_acquire)){
                ctx->active=active;ctx->pending=pending;ctx->guess=guess;ctx->k=k;return 4;
            }
        }
        PSTART;PCOUNT;R12_REPAIR(0);const double input=x?x[k]:dc; V xi=B(input);uint64_t valid=0,preferred=0,below=0;V maxmin=B(-INFINITY),minmax=B(INFINITY);int bracket=active==0xffffffu;
        double predicted=guess+R10_OFFSET;V threshold=B(predicted);
        for(int g=0;g<3;g++){
            const int j=8*g;__mmask8 parent=(__mmask8)(active>>j);if(!parent)continue;
            V a=LD(st[0]+j),b=LD(st[1]+j),cc=LD(st[2]+j),dd=LD(st[3]+j),ee=LD(st[4]+j),f=LD(st[5]+j),gg=LD(st[6]+j);
            /* Consume the prior selection exactly once, then reuse the
             * resulting registers for current-layer child evaluation. */
            if(k){
                __mmask8 posmask=(__mmask8)(pending>>j);
                V u=LD(ev+j),v=ADD(u,a);
                const sdm7_coeff *c=&pinned_c;
                a=SUB(MUL(B(c->c[0][0]),u),MUL(B(c->c[0][2]),v));u=v;
                v=ADD(u,b);b=ADD(SUB(MUL(B(c->c[1][0]),u),MUL(B(c->c[1][2]),v)),cc);cc=SUB(MUL(B(c->c[1][1]),u),MUL(B(c->c[1][3]),v));u=v;
                v=ADD(u,dd);dd=ADD(SUB(MUL(B(c->c[2][0]),u),MUL(B(c->c[2][2]),v)),ee);ee=SUB(MUL(B(c->c[2][1]),u),MUL(B(c->c[2][3]),v));u=v;
                v=ADD(u,f);f=ADD(SUB(MUL(B(c->c[3][0]),u),MUL(B(c->c[3][2]),v)),gg);gg=SUB(MUL(B(c->c[3][1]),u),MUL(B(c->c[3][3]),v));
                ST(st[0]+j,a);ST(st[1]+j,b);ST(st[2]+j,cc);ST(st[3]+j,dd);ST(st[4]+j,ee);ST(st[5]+j,f);ST(st[6]+j,gg);
                if(k<=64){I lo=ILD(bits+j);IST(bits+j,_mm512_mask_or_epi64(lo,posmask,lo,IB(UINT64_C(1)<<(k-1))));}
                else{I hi=ILD(upper+j);IST(upper+j,_mm512_mask_or_epi64(hi,posmask,hi,IB(UINT64_C(1)<<(k-65))));}
            }

            V cs=ADD(ADD(ADD(a,b),dd),f),q=ADD(xi,cs);ST(qv+j,q);
            parent&=CMP(ABS(q),B(p->q_cap),_CMP_LE_OQ);
            V dc0=LD(ds+j);
            I low=ILD(bits+j),high=k>=64?ILD(upper+j):_mm512_setzero_si512();
            /* Path code is oldest-first in the low bits. Before adding this
             * child, count the 27 immediately preceding bits. */
            I pop=preceding_population(low,high,r->history,k);
            V cross=FMA(B(direct_cross[6]),gg,FMA(B(direct_cross[5]),f,FMA(B(direct_cross[4]),ee,FMA(B(direct_cross[3]),dd,FMA(B(direct_cross[2]),cc,FMA(B(direct_cross[1]),b,MUL(B(direct_cross[0]),a)))))));
            __mmask8 mn=parent,mp=parent;
            if(r->samples+(uint64_t)k>=27){
                /* Previous legal 28-bit window implies preceding 27-bit
                 * population is in [3,24]. Do not repeat those two bounds. */
                mn&=ICMP(pop,IB(4),_MM_CMPINT_GE);
                mp&=ICMP(pop,IB(23),_MM_CMPINT_LE);
                if(!k||r->samples+(uint64_t)k==27){mn&=ICMP(pop,IB(24),_MM_CMPINT_LE);mp&=ICMP(pop,IB(3),_MM_CMPINT_GE);}
            }
            V dn=ADD(dc0,SUB(B(-1.),xi)),dp=ADD(dc0,SUB(B(1.),xi));ST(dnv+j,dn);ST(dpv+j,dp);
            /* Prior legal DC is within [-cap,cap]. Since |input|<=.5,
             * negative and positive children move monotonically in their
             * respective directions even after round-to-nearest. */
            mn&=CMP(dn,B(-p->dc_cap),_CMP_GE_OQ);mp&=CMP(dp,B(p->dc_cap),_CMP_LE_OQ);
            if(!k){mn&=CMP(dn,B(p->dc_cap),_CMP_LE_OQ);mp&=CMP(dp,B(-p->dc_cap),_CMP_GE_OQ);}
            V base=FMA(B(-p->terminal),MUL(cs,cs),LD(ep+j));
            V pe=SUB(B(1.),q),db=SUB(dc0,xi);
            V rp=FMA(B(p->dcpen),MUL(dp,dp),FMA(pe,FMA(B(direct_norm),pe,cross),base));
            V half=FMA(B(-2.*direct_norm),q,FMA(B(2.*p->dcpen),db,cross));
            V rn=FMA(B(-2.),half,rp);
            int i=16*g;ST(rank+i,rn);ST(rank+i+8,rp);
            valid|=((uint64_t)mn<<i)|((uint64_t)mp<<(i+8));
            below|=((uint64_t)(mn&CMP(rn,threshold,_CMP_LT_OQ))<<i)|((uint64_t)(mp&CMP(rp,threshold,_CMP_LT_OQ))<<(i+8));
        }
        PEND(0);if(!valid)return 2;
        int keep=k==horizon-1?1:w;
#ifdef SDM7_R5_VERIFY_RANK
        _Alignas(64) double rr[48]={0};uint64_t ll[48]={0},hh[48]={0};
        for(uint64_t m=valid;m;m&=m-1){int i=CT(m),j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;
            ll[i]=bits[j]|(k<64?bit<<k:0);hh[i]=k>=64?upper[j]|(bit<<(k-64)):0;
            rr[i]=r12_replay_rank(s,x,dc,d,ll[i],hh[i],k);assert(fabs(rr[i]-rank[i])<=R12_EPS/2);}
        double unused=0.;uint64_t expected=select_mask(valid,keep,rr,hh,ll,6,&unused);
#endif
        /* A full beam with a legal child for every parent has 24 minima.
         * The largest minimum and smallest maximum bound the cutoff. */
        if(keep==24&&PC(below)==24 && (valid&ranks_lt(rank,predicted-R12_EPS))==below && (valid&ranks_lt(rank,predicted+R12_EPS))==below){
            guess=predicted;valid=below;
        }else if(keep==24&&PC(below)>=23&&PC(below)<=25){
            valid=r12_r10_known_partition(valid,below,keep,rank,bits,upper,s,x,dc,d,k,&guess,predicted);
        }else{
            if(bracket){for(int g=0;g<3;g++){
                int i=16*g;V nr=_mm512_mask_mov_pd(B(INFINITY),(__mmask8)(valid>>i),LD(rank+i)),pr=_mm512_mask_mov_pd(B(INFINITY),(__mmask8)(valid>>(i+8)),LD(rank+i+8));
                maxmin=_mm512_max_pd(maxmin,_mm512_min_pd(nr,pr));minmax=_mm512_min_pd(minmax,_mm512_max_pd(nr,pr));
                unsigned pos=CMP(pr,nr,_CMP_LT_OQ);preferred|=((uint64_t)(pos^255u)<<i)|((uint64_t)pos<<(i+8));
            }}
            double lo=0.,hi=0.;if(bracket){hi=_mm512_reduce_max_pd(maxmin);lo=_mm512_reduce_min_pd(minmax);bracket=isfinite(hi)&&PC(preferred)==24&&((preferred&valid)==preferred);}
            valid=r12_certify_bounded(valid,keep,rank,bits,upper,s,x,dc,d,k,&guess,lo,hi,preferred,bracket);
        }
#ifdef SDM7_R5_VERIFY_RANK
        assert(valid==expected);
#endif
        if(k==63&&launch_depth>=64&&horizon>64){
            /* st and bits include precisely the first 63 committed steps. */
            memcpy(ctx->root63,st,sizeof(ctx->root63));
            memcpy(ctx->prefix63,bits,sizeof(ctx->prefix63));
            ctx->active63=active;
        }
        if(k+1==launch_depth&&k<horizon-1)ctx->np=r8_predict(valid,rank,bits,k,ctx->pred,plurality);
        if(k==horizon-1){ctx->k=horizon;int i=CT(valid);*result=bits[(i/16)*8+i%8]|(k<64?((uint64_t)((i&8)!=0)<<k):0);return 0;}
        PEND(1);
        /* Retain one selected child in each live parent slot. Only parents
         * with two selected children need copying; holes are disjoint from
         * all source parents. Copy before advancing the seven state lanes. */
        uint32_t neg=(uint32_t)_pext_u64(valid,UINT64_C(0x00ff00ff00ff));
        uint32_t pos=(uint32_t)_pext_u64(valid,UINT64_C(0xff00ff00ff00));
        uint32_t live=neg|pos,dup=neg&pos,positive=pos&~neg,holes=(~live)&0xffffffu;
        for(int g=0;g<3;g++){
            int j=8*g,i=16*g;__mmask8 m=(__mmask8)(positive>>j);
            ST(ep+j,_mm512_mask_blend_pd(m,LD(rank+i),LD(rank+i+8)));
            if((live>>j)&255u){ST(ds+j,_mm512_mask_blend_pd(m,LD(dnv+j),LD(dpv+j)));ST(ev+j,SUB(_mm512_mask_blend_pd(m,B(-1.),B(1.)),LD(qv+j)));}
        }
#ifdef SDM7_R5_VERIFY_RANK
        assert(PC(holes)>=PC(dup));
#endif
        while(dup){
            int from=__builtin_ctz(dup),to=__builtin_ctz(holes);dup&=dup-1;holes&=holes-1;
            int i=(from/8)*16+8+from%8;
            for(int l=0;l<7;l++)st[l][to]=st[l][from];
            bits[to]=bits[from];if(k>=64)upper[to]=upper[from];
            ep[to]=rank[i];ds[to]=dpv[from];ev[to]=1.-qv[from];
            live|=1u<<to;positive|=1u<<to;
        }
#ifdef SDM7_R5_VERIFY_RANK
        assert(PC(live)==PC(valid)&&(positive&~live)==0);
#endif
        active=live;pending=positive;
        PEND(2);
    }
    ctx->active=active;ctx->pending=pending;ctx->guess=guess;ctx->k=end;
    return 4; /* exact resumable frontier, not a completed plan */
}
#ifndef R9_HANDOFF_NS
#define R9_HANDOFF_NS 2000u
#endif
/* Linux serialized-owner experimental API. A slot's job fields and frontier
 * belong to the worker from epoch release until done release. The main
 * thread can cancel during ownership but cannot read the frontier or reuse
 * the slot until it acquires done. Losing jobs never delay a miss. */
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>
#include <assert.h>
#include "overlap.h"
typedef struct r9_pool r9_pool;
typedef struct {
    _Alignas(64) _Atomic uint64_t epoch;
    _Atomic int cancel,handoff;
    _Alignas(64) _Atomic uint64_t done;
    pthread_t thread;r9_pool *pool;
    int cpu,assigned,horizon,rc,cached;
    uint64_t prefix,result,issued;
    const double *x;double dc;
    sdm7_state root,next;sdm7_stats stats;
    r9_frontier *ctx;
} r9_slot;
struct r9_pool {
    pthread_mutex_t lock;pthread_cond_t cv;
    _Alignas(64) _Atomic int running,busy;
    int n,cpu0,stop,parked,failed,depth,work,plurality;
    r9_slot slot[3];r9_frontier *mainctx;
    r9_frontier frontier[4];
    uint64_t counters[14];
};
static inline uint64_t r9_now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec;}
static inline void r9_replay_root(r9_slot *s){
    s->next=s->root;
    if(s->cached){
        double q=quantizer_input(s->next.s,s->x?s->x[63]:s->dc),e;
        advance(&pinned_c,s->next.s,q,(s->prefix>>63)?1:-1,&q,&e);
        uint64_t p=s->prefix;
        /* Last 28 path bits, oldest-first in prefix; newest-first in history. */
        p=((p&UINT64_C(0x5555555555555555))<<1)|((p>>1)&UINT64_C(0x5555555555555555));
        p=((p&UINT64_C(0x3333333333333333))<<2)|((p>>2)&UINT64_C(0x3333333333333333));
        p=((p&UINT64_C(0x0f0f0f0f0f0f0f0f))<<4)|((p>>4)&UINT64_C(0x0f0f0f0f0f0f0f0f));
        s->stats.history=(uint32_t)__builtin_bswap64(p)&0xfffffffU;
        s->stats.samples+=64;return;
    }
    for(int k=0;k<64;k++){
        double q=quantizer_input(s->next.s,s->x?s->x[k]:s->dc),e;
        int y=(s->prefix>>k)&1u?1:-1;
        advance(&pinned_c,s->next.s,q,y,&q,&e);
        s->stats.history=((s->stats.history<<1)|(y>0))&0xfffffffU;
        s->stats.samples++;
    }
}
static void *r9_worker(void *arg){
    r9_slot *s=arg;r9_pool *p=s->pool;cpu_set_t mask;
    CPU_ZERO(&mask);CPU_SET(s->cpu,&mask);
    int bad=pthread_setaffinity_np(pthread_self(),sizeof(mask),&mask)!=0||!sdm7_fp_ok();
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,NULL);
    pthread_mutex_lock(&p->lock);p->failed|=bad;
    for(;;){
        p->parked++;pthread_cond_broadcast(&p->cv);
        while(!p->stop&&!atomic_load_explicit(&p->running,memory_order_acquire))pthread_cond_wait(&p->cv,&p->lock);
        if(p->stop){pthread_mutex_unlock(&p->lock);return NULL;}
        uint64_t seen=atomic_load_explicit(&s->epoch,memory_order_acquire);
        p->parked--;pthread_cond_broadcast(&p->cv);pthread_mutex_unlock(&p->lock);
        while(atomic_load_explicit(&p->running,memory_order_acquire)){
            uint64_t epoch=atomic_load_explicit(&s->epoch,memory_order_acquire);
            if(epoch==seen){_mm_pause();continue;}
            if(atomic_load_explicit(&s->cancel,memory_order_acquire))s->rc=3;
            else{
                r9_replay_root(s);s->rc=r9_init(s->ctx,s->next.s);
                if(!s->rc){int end=p->work<s->horizon?p->work:s->horizon;
                    s->rc=r9_layers(s->ctx,s->horizon,end,s->next.s,s->x?s->x+64:NULL,s->dc,&s->stats,&s->result,p->depth,p->plurality,&s->cancel,&s->handoff);}
            }
            seen=epoch;atomic_store_explicit(&s->done,epoch,memory_order_release);
        }
        pthread_mutex_lock(&p->lock);
    }
}
void *sdm7_r9_spec_create(const int *cpus,int n,int depth,int work,int plurality){
    if(!cpus||n<2||n>4||(depth<64||depth>112||depth%4)||work<16||work>128||work%4||(plurality!=0&&plurality!=1)||!sdm7_fp_ok()||!__builtin_cpu_supports("avx512f")||!__builtin_cpu_supports("avx512dq")||!__builtin_cpu_supports("avx512vl")||!__builtin_cpu_supports("avx512vpopcntdq")||!__builtin_cpu_supports("bmi2")||!__builtin_cpu_supports("popcnt"))return NULL;
    for(int i=0;i<n;i++){if(cpus[i]<0||cpus[i]>=CPU_SETSIZE)return NULL;for(int j=0;j<i;j++)if(cpus[i]==cpus[j])return NULL;}
    r9_pool *p=NULL;if(posix_memalign((void **)&p,64,sizeof(*p)))return NULL;memset(p,0,sizeof(*p));
    if(pthread_mutex_init(&p->lock,NULL)){free(p);return NULL;}if(pthread_cond_init(&p->cv,NULL)){pthread_mutex_destroy(&p->lock);free(p);return NULL;}
    atomic_init(&p->running,0);atomic_init(&p->busy,0);p->n=n;p->cpu0=cpus[0];p->depth=depth;p->work=work;p->plurality=plurality;p->mainctx=&p->frontier[0];
    int made=0;for(int i=0;i<n-1;i++){r9_slot *s=&p->slot[i];atomic_init(&s->epoch,0);atomic_init(&s->done,0);atomic_init(&s->cancel,0);atomic_init(&s->handoff,0);s->pool=p;s->cpu=cpus[i+1];s->ctx=&p->frontier[i+1];if(pthread_create(&s->thread,NULL,r9_worker,s))break;made++;}
    pthread_mutex_lock(&p->lock);while(p->parked<made)pthread_cond_wait(&p->cv,&p->lock);int bad=made!=n-1||p->failed;if(bad){p->stop=1;pthread_cond_broadcast(&p->cv);}pthread_mutex_unlock(&p->lock);
    if(!bad)return p;
    for(int i=0;i<made;i++)pthread_join(p->slot[i].thread,NULL);
    pthread_cond_destroy(&p->cv);pthread_mutex_destroy(&p->lock);free(p);return NULL;
}
void sdm7_r9_spec_destroy(void *opaque){
    r9_pool *p=opaque;if(!p)return;
    pthread_mutex_lock(&p->lock);p->stop=1;pthread_cond_broadcast(&p->cv);pthread_mutex_unlock(&p->lock);
    for(int i=0;i<p->n-1;i++)pthread_join(p->slot[i].thread,NULL);
    pthread_cond_destroy(&p->cv);pthread_mutex_destroy(&p->lock);free(p);
}
void sdm7_r9_spec_stats(void *opaque,uint64_t out[14]){r9_pool *p=opaque;if(!p||!out)return;memcpy(out,p->counters,sizeof(p->counters));}
/* Poll previously cancelled work without blocking. Count it once, then allow
 * reuse. issued is coordinator-owned; done is the worker release fence. */
static int r9_reap(r9_pool *p,r9_slot *s){
    if(!s->issued)return 1;
    if(atomic_load_explicit(&s->done,memory_order_acquire)!=s->issued)return 0;
    if(s->rc==3)p->counters[5]++;
    s->issued=0;return 1;
}
static void r9_launch(r9_pool *p,int horizon,const double *root,const double *x,double dc,const sdm7_stats *r,int limit,int refresh){
    if(horizon<64||!p->mainctx->np)return;
    if(refresh)for(int j=0;j<p->n-1;j++){
        r9_slot *slot=&p->slot[j];if(!slot->assigned)continue;int found=0;
        for(uint32_t m=p->mainctx->active;m;m&=m-1){int l=__builtin_ctz(m);uint64_t code=p->mainctx->bits[l];if(p->mainctx->k==64)code|=(uint64_t)((p->mainctx->pending>>l)&1u)<<63;if(code==slot->prefix){found=1;break;}}
        if(!found){slot->assigned=0;atomic_store_explicit(&slot->cancel,1,memory_order_release);}
    }
    uint64_t start=r9_now();int pred=0,launched=0;p->counters[1]+=!refresh;
    for(int i=0;i<p->n-1&&pred<p->mainctx->np&&launched<limit;i++){
        r9_slot *s=&p->slot[i];if(s->assigned)continue;if(!r9_reap(p,s)){p->counters[9]++;continue;}
        for(;pred<p->mainctx->np;pred++){int used=0;for(int j=0;j<p->n-1;j++)if(p->slot[j].assigned&&p->slot[j].prefix==p->mainctx->pred[pred])used=1;if(!used)break;}if(pred==p->mainctx->np)break;launched++;
        s->assigned=1;s->prefix=p->mainctx->pred[pred++];s->horizon=horizon;s->x=x;s->dc=dc;memcpy(s->root.s,root,sizeof(s->root.s));s->stats=*r;
        s->cached=0;uint64_t key=s->prefix&UINT64_C(0x7fffffffffffffff);
        for(uint32_t m=p->mainctx->active63;m;m&=m-1){
            int j=__builtin_ctz(m);
            if(p->mainctx->prefix63[j]!=key)continue;
            for(int l=0;l<7;l++)s->root.s[l]=p->mainctx->root63[l][j];
            s->cached=1;break;
        }
        atomic_store_explicit(&s->cancel,0,memory_order_relaxed);
        atomic_store_explicit(&s->handoff,0,memory_order_relaxed);
        uint64_t epoch=atomic_load_explicit(&s->epoch,memory_order_relaxed)+1;
        /* Reserve zero for idle even after theoretical epoch wrap. */
        if(!epoch)epoch=1;
        s->issued=epoch;p->counters[4]++;atomic_store_explicit(&s->epoch,epoch,memory_order_release);
    }
    p->counters[7]+=r9_now()-start;
}
static int r9_collect(r9_pool *p,uint64_t prefix,const sdm7_state *root,const sdm7_stats *r,const double *x,double dc,int horizon,uint64_t *result,int *rc){
    uint64_t start=r9_now();r9_slot *match=NULL;int any=0;
    for(int i=0;i<p->n-1;i++){
        r9_slot *s=&p->slot[i];if(!s->assigned)continue;
        any=1;s->assigned=0;
        if(s->prefix==prefix&&s->horizon==horizon&&(s->x?s->x+64:NULL)==x&&s->dc==dc)match=s;
        else atomic_store_explicit(&s->cancel,1,memory_order_release);
    }
    if(!any)return 0;
    int hit=0;
    if(match){
        if(atomic_load_explicit(&match->done,memory_order_acquire)==match->issued)p->counters[8]++;
        else{
            atomic_store_explicit(&match->handoff,1,memory_order_release);
            p->counters[12]++;
            uint64_t deadline=r9_now()+R9_HANDOFF_NS;
            while(atomic_load_explicit(&match->done,memory_order_acquire)!=match->issued){
                if(r9_now()>=deadline){atomic_store_explicit(&match->cancel,1,memory_order_release);p->counters[13]++;match=NULL;break;}
                _mm_pause();
            }
        }
        if(match){
        if((match->rc==0||match->rc==2||(match->rc==4&&match->ctx->k>0))&&memcmp(match->next.s,root->s,sizeof(root->s))==0&&match->stats.history==r->history&&match->stats.samples==r->samples){
            *rc=match->rc;if(*rc==0)*result=match->result;
            if(*rc==4){r9_frontier *tmp=p->mainctx;p->mainctx=match->ctx;match->ctx=tmp;p->counters[10]+=(uint64_t)p->mainctx->k;}
            else if(*rc==0)p->counters[10]+=(uint64_t)horizon;
            hit=1;
        }
        r9_reap(p,match);
        }
    }
    if(hit)p->counters[2]++;else p->counters[3]++;
    p->counters[6]+=r9_now()-start;return hit;
}
static int r9_pinned(const sdm7_coeff *c,const sdm7_viability *p){return p->width==24&&!memcmp(c,&pinned_c,sizeof(*c))&&p->terminal==pinned_p.terminal&&p->dcpen==pinned_p.dcpen&&p->dc_cap==pinned_p.dc_cap&&p->q_cap==pinned_p.q_cap&&p->energy_cap==pinned_p.energy_cap&&!memcmp(p->L,pinned_p.L,sizeof(p->L))&&!memcmp(p->dc,pinned_p.dc,sizeof(p->dc));}
static int r9_input_ok(const double *x,int h){if(x)for(int k=0;k<h;k++)if(!isfinite(x[k])||fabs(x[k])>.5)return 0;return 1;}
int sdm7_r9_spec_run(void *opaque,const sdm7_coeff *c,const sdm7_viability *p,sdm7_state *st,const double *x,double dc,int8_t *out,size_t n,size_t available,int final,sdm7_stats *r){
    r9_pool *pool=opaque;cpu_set_t aff;
    if(!pool||!sdm7_fp_ok()||pthread_getaffinity_np(pthread_self(),sizeof(aff),&aff)||CPU_COUNT(&aff)!=1||!CPU_ISSET(pool->cpu0,&aff))return -1;
    int expected=0;if(!atomic_compare_exchange_strong(&pool->busy,&expected,1))return -1;
    int old;pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,&old);int rc=0;
    if(!c||!p||!st||!r||p->horizon<64||p->horizon>128||p->width<1||p->width>VMAX_W||n%64||(!x&&(!isfinite(dc)||fabs(dc)>.5))||!isfinite(p->q_cap)||p->q_cap<=0.||available<n||(!final&&x&&available-n<(size_t)(p->horizon-64))){rc=-1;goto done;}
    if(!r9_pinned(c,p)){rc=sdm7_run_overlap(c,p,st,x,dc,out,n,available,final,r);goto done;}
    pthread_mutex_lock(&pool->lock);atomic_store_explicit(&pool->running,1,memory_order_release);pthread_cond_broadcast(&pool->cv);while(pool->parked)pthread_cond_wait(&pool->cv,&pool->lock);pthread_mutex_unlock(&pool->lock);
    uint64_t committed=0;
    for(size_t i=0;i<n;i+=64){
        pool->counters[0]++;int horizon=p->horizon;if(x&&available-i<(size_t)horizon)horizon=(int)(available-i);
        const double *in=x?x+i:NULL;if(!r9_input_ok(in,horizon)){rc=-1;break;}
        uint64_t bits=0;
        if(!r9_collect(pool,committed,st,r,in,dc,horizon,&bits,&rc)){
            rc=r9_init(pool->mainctx,st->s);
            if(rc==5){pool->counters[11]++;rc=viable_plan_simd(horizon,st->s,in,dc,r,&bits);}
            else rc=4;
        }
        if(rc==4){
            int launch=pool->depth<horizon?pool->depth:horizon;
            int next_h=p->horizon,can_launch=n-i>64;
            if(x&&can_launch&&available-i-64<(size_t)next_h)next_h=(int)(available-i-64);
            if(can_launch)can_launch=r9_input_ok(in?in+64:NULL,next_h);
            int early=launch-16;if(early<64)early=64;
            int first=0;
            if(can_launch&&pool->n>=3&&early<launch&&pool->mainctx->k<early){
                rc=r9_layers(pool->mainctx,horizon,early,st->s,in,dc,r,&bits,early,pool->plurality,NULL,NULL);
                if(rc==4){r9_launch(pool,next_h,st->s,in,dc,r,1,0);first=1;}
            }
            if(rc==4&&pool->mainctx->k<launch)rc=r9_layers(pool->mainctx,horizon,launch,st->s,in,dc,r,&bits,pool->depth,pool->plurality,NULL,NULL);
            if(rc==4){
                if(can_launch)r9_launch(pool,next_h,st->s,in,dc,r,pool->n-1,first);
                rc=r9_layers(pool->mainctx,horizon,horizon,st->s,in,dc,r,&bits,pool->depth,pool->plurality,NULL,NULL);
            }
        }
        if(rc)break;
        for(int k=0;k<64;k++){
            double q=quantizer_input(st->s,in?in[k]:dc),e;int y=(bits>>k)&1u?1:-1;
            advance(c,st->s,q,y,&q,&e);if(out)out[i+k]=(int8_t)y;
            if(observe(st->s,q,e,y,r)){rc=1;break;}
        }
        if(rc)break;
        committed=bits;
    }
    /* No worker may retain a caller input pointer across return. */
    for(int i=0;i<pool->n-1;i++){r9_slot *s=&pool->slot[i];s->assigned=0;if(s->issued)atomic_store_explicit(&s->cancel,1,memory_order_release);}
    for(int i=0;i<pool->n-1;i++){r9_slot *s=&pool->slot[i];while(!r9_reap(pool,s))_mm_pause();}
    pthread_mutex_lock(&pool->lock);atomic_store_explicit(&pool->running,0,memory_order_release);while(pool->parked<pool->n-1)pthread_cond_wait(&pool->cv,&pool->lock);pthread_mutex_unlock(&pool->lock);
    done:atomic_store(&pool->busy,0);pthread_setcancelstate(old,NULL);return rc;
}
static SIMD_ATTR int r12_plan(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
    r9_frontier ctx;if(r9_init(&ctx,s))return viable_plan_r4(horizon,s,x,dc,r,result);
    return r9_layers(&ctx,horizon,horizon,s,x,dc,r,result,0,0,NULL,NULL);
}
#endif
static inline int overlap_dispatch(const sdm7_coeff *c,const sdm7_viability *p,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    if(p->width==24 && __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq") &&
       __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512vpopcntdq") &&
       __builtin_cpu_supports("bmi2") && __builtin_cpu_supports("popcnt") && !memcmp(c,&pinned_c,sizeof(*c)) &&
       p->terminal==pinned_p.terminal && p->dcpen==pinned_p.dcpen && p->dc_cap==pinned_p.dc_cap && p->q_cap==pinned_p.q_cap && p->energy_cap==pinned_p.energy_cap &&
       !memcmp(p->L,pinned_p.L,sizeof(p->L)) && !memcmp(p->dc,pinned_p.dc,sizeof(p->dc)))
        return r12_plan(p->horizon,s,x,dc,r,result);
#endif
    return viable_plan_overlap(c,p,s,x,dc,r,result);
}
