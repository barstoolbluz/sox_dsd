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
#define SIMD_ATTR __attribute__((target("avx2,fma,bmi2,popcnt")))
typedef __m256d V;typedef __m256i I;
#define ADD(a,b) _mm256_add_pd((a),(b))
#define SUB(a,b) _mm256_sub_pd((a),(b))
#define MUL(a,b) _mm256_mul_pd((a),(b))
#define B(x) _mm256_set1_pd((x))
#define ABS(x) _mm256_andnot_pd(B(-0.0),(x))
#define LD(x) _mm256_load_pd(x)
#define ST(x,v) _mm256_store_pd((x),(v))
#define CMP(a,b,op) ((unsigned)_mm256_movemask_pd(_mm256_cmp_pd((a),(b),(op))))
#define PC(v) __builtin_popcountll(v)
#define CT(v) __builtin_ctzll(v)
static SIMD_ATTR inline I mask4(unsigned m){return _mm256_cmpgt_epi64(_mm256_and_si256(_mm256_set1_epi64x(m),_mm256_setr_epi64x(1,2,4,8)),_mm256_setzero_si256());}
static SIMD_ATTR inline V blend4(unsigned m,V a,V b){return _mm256_blendv_pd(a,b,_mm256_castsi256_pd(mask4(m)));}
static SIMD_ATTR inline I or4(I a,unsigned m,I b){return _mm256_or_si256(a,_mm256_and_si256(mask4(m),b));}
static SIMD_ATTR inline I pop4(I a){
    const I lut=_mm256_setr_epi8(0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4,0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4);
    I mask=_mm256_set1_epi8(15),lo=_mm256_and_si256(a,mask),hi=_mm256_and_si256(_mm256_srli_epi16(a,4),mask);
    return _mm256_sad_epu8(_mm256_add_epi8(_mm256_shuffle_epi8(lut,lo),_mm256_shuffle_epi8(lut,hi)),_mm256_setzero_si256());
}
static SIMD_ATTR inline unsigned icmp4(I a,I b,int op){
    I z=op==_MM_CMPINT_GE?_mm256_cmpgt_epi64(b,a):_mm256_cmpgt_epi64(a,b);
    return 15u^(unsigned)_mm256_movemask_pd(_mm256_castsi256_pd(z));
}
/* A partition in the exact key order. We deliberately do not sort survivors:
 * a path has no dependency on the other paths' traversal order. */
/* Compare all six groups in parallel with an explicitly unrolled mask
 * reduction. Arrays are initialized even for skipped lanes; active masks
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
static SIMD_ATTR inline uint64_t ranks_le(const double *rank,double pivot){V key=B(pivot);uint64_t mask=0;for(int g=0;g<12;g++)mask|=(uint64_t)CMP(LD(rank+4*g),key,_CMP_LE_OQ)<<(4*g);return mask;}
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
#ifdef SDM7_R5_VERIFY_RANK
/* Debug-only independent scalar exact selection on every explored layer.
 * Never compiled into the timed or soak libraries. */
static uint64_t check_exact_layer(uint64_t valid,int w,const double *rank,const uint64_t *bits,const uint64_t *upper,const double st[7][32],const double *cost,double input,int k){
    int order[48],n=0;double rr[48];uint64_t hi[48],lo[48];
    uint64_t m=valid;while(m){int i=CT(m);m&=m-1;rr[i]=exact_parent_rank(st,cost,input,i);assert(isfinite(rr[i])&&fabs(rr[i]-rank[i])<=0x1.5p-18);
        int j=(i/16)*8+i%8;uint64_t bit=(i&8)!=0;lo[i]=bits[j]|(k<64?bit<<k:0);hi[i]=k>=64?upper[j]|(bit<<(k-64)):0;
        int pos=n;while(pos){int q=order[pos-1];if(rr[q]<rr[i]||(rr[q]==rr[i]&&(hi[q]<hi[i]||(hi[q]==hi[i]&&lo[q]<=lo[i]))))break;order[pos]=q;pos--;}order[pos]=i;n++;
    }
    uint64_t selected=0;for(int j=0;j<n&&j<w;j++)selected|=UINT64_C(1)<<order[j];return selected;
}
#endif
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
typedef __m256d H; typedef __m256i J;
#define HADD _mm256_add_pd
#define HSUB _mm256_sub_pd
#define HMUL _mm256_mul_pd
#define HB _mm256_set1_pd
#define HABS(x) _mm256_andnot_pd(HB(-0.0),(x))
#define HLD _mm256_load_pd
#define HST _mm256_store_pd
#define HCMP CMP
#define JLD(x) _mm256_load_si256((const __m256i *)(x))
#define JST(x,v) _mm256_store_si256((__m256i *)(x),(v))
#define JB(x) _mm256_set1_epi64x((long long)(x))
#define JCMP icmp4
#define HFMA _mm256_fmadd_pd
static SIMD_ATTR inline J population4(J low,J high,uint32_t history,int k){
    if(k<27){unsigned old=__builtin_popcount(history&((1u<<(27-k))-1u));return _mm256_add_epi64(pop4(low),JB(old));}
    if(k<64)return pop4(_mm256_srl_epi64(low,_mm_cvtsi32_si128(k-27)));
    if(k<91)return pop4(_mm256_or_si256(_mm256_srl_epi64(low,_mm_cvtsi32_si128(k-27)),_mm256_sll_epi64(high,_mm_cvtsi32_si128(91-k))));
    return pop4(_mm256_srl_epi64(high,_mm_cvtsi32_si128(k-91)));
}
static SIMD_ATTR inline double max4(H a){H b=_mm256_permute2f128_pd(a,a,1);a=_mm256_max_pd(a,b);b=_mm256_permute_pd(a,5);return _mm_cvtsd_f64(_mm256_castpd256_pd128(_mm256_max_pd(a,b)));}
static SIMD_ATTR inline double min4(H a){H b=_mm256_permute2f128_pd(a,a,1);a=_mm256_min_pd(a,b);b=_mm256_permute_pd(a,5);return _mm_cvtsd_f64(_mm256_castpd256_pd128(_mm256_min_pd(a,b)));}
static SIMD_ATTR int viable_plan_simd(int horizon,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
    for(int j=0;j<7;j++)if(!(fabs(s[j])<=R5_DOMAIN)){sdm7_viability p=pinned_p;p.horizon=horizon;return viable_plan_overlap(&pinned_c,&p,s,x,dc,r,result);}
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
        PSTART;PCOUNT;const double input=x?x[k]:dc; H xi=HB(input);uint64_t valid=0,preferred=0;H maxmin=HB(-INFINITY),minmax=HB(INFINITY);int bracket=active==0xffffffu;
        for(int h=0;h<6;h++){
            const int j=4*h,g=h/2,off=j&4;unsigned parent=(unsigned)((active>>j)&15u);if(!parent)continue;
            H a=HLD(st[0]+j),b=HLD(st[1]+j),cc=HLD(st[2]+j),dd=HLD(st[3]+j),ee=HLD(st[4]+j),f=HLD(st[5]+j),gg=HLD(st[6]+j);
            /* Consume the prior selection exactly once, then reuse the
             * resulting registers for current-layer child evaluation. */
            if(k){
                unsigned posmask=(unsigned)((pending>>j)&15u);
                H y=blend4(posmask,HB(-1.),HB(1.)),u=HSUB(y,HLD(qv+j)),v=HADD(u,a);
                const sdm7_coeff *c=&pinned_c;
                a=HSUB(HMUL(HB(c->c[0][0]),u),HMUL(HB(c->c[0][2]),v));u=v;
                v=HADD(u,b);b=HADD(HSUB(HMUL(HB(c->c[1][0]),u),HMUL(HB(c->c[1][2]),v)),cc);cc=HSUB(HMUL(HB(c->c[1][1]),u),HMUL(HB(c->c[1][3]),v));u=v;
                v=HADD(u,dd);dd=HADD(HSUB(HMUL(HB(c->c[2][0]),u),HMUL(HB(c->c[2][2]),v)),ee);ee=HSUB(HMUL(HB(c->c[2][1]),u),HMUL(HB(c->c[2][3]),v));u=v;
                v=HADD(u,f);f=HADD(HSUB(HMUL(HB(c->c[3][0]),u),HMUL(HB(c->c[3][2]),v)),gg);gg=HSUB(HMUL(HB(c->c[3][1]),u),HMUL(HB(c->c[3][3]),v));
                HST(st[0]+j,a);HST(st[1]+j,b);HST(st[2]+j,cc);HST(st[3]+j,dd);HST(st[4]+j,ee);HST(st[5]+j,f);HST(st[6]+j,gg);
                if(k<=64){J lo=JLD(bits+j);JST(bits+j,or4(lo,posmask,JB(UINT64_C(1)<<(k-1))));}
                else{J hi=JLD(upper+j);JST(upper+j,or4(hi,posmask,JB(UINT64_C(1)<<(k-65))));}
            }
#ifdef SDM7_R6_VERIFY_LANES
            for(unsigned m=(unsigned)parent;m;m&=m-1){int lane=j+__builtin_ctz(m);verify_fixed_lane(s,x,dc,d,k,bits[lane],upper[lane],st,acc,ds,lane);}
#endif
            H cs=HADD(HADD(HADD(a,b),dd),f),q=HADD(xi,cs);HST(qv+j,q);
            parent&=HCMP(HABS(q),HB(p->q_cap),_CMP_LE_OQ);
            if(!parent)continue;
            H ac=HLD(acc+j),dc0=HLD(ds+j);
            J low=JLD(bits+j),high=k>=64?JLD(upper+j):_mm256_setzero_si256();
            /* Path code is oldest-first in the low bits. Before adding this
             * child, count the 27 immediately preceding bits. */
            J pop=population4(low,high,r->history,k);
            H cross=HFMA(HB(lyap_cross[6]),gg,HFMA(HB(lyap_cross[5]),f,HFMA(HB(lyap_cross[4]),ee,HFMA(HB(lyap_cross[3]),dd,HFMA(HB(lyap_cross[2]),cc,HFMA(HB(lyap_cross[1]),b,HMUL(HB(lyap_cross[0]),a)))))));
            H energy=HSUB(HLD(ep+j),HMUL(cs,cs));
            H neg_rank=HB(INFINITY),pos_rank=HB(INFINITY);
            for(int bit=0;bit<2;bit++){
                int i=16*g+off+8*bit;double y=bit?1.:-1.;
                unsigned mask=parent;
                if(r->samples+(uint64_t)k>=27){mask&=JCMP(pop,JB(4-bit),_MM_CMPINT_GE)&JCMP(pop,JB(24-bit),_MM_CMPINT_LE);}
                H dv=HADD(dc0,HSUB(HB(y),xi));
                mask&=HCMP(HABS(dv),HB(p->dc_cap),_CMP_LE_OQ);
                if(!mask)continue;
                H e=HSUB(HB(y),q),cv=HADD(ac,HADD(HMUL(e,e),HMUL(HMUL(HB(p->dcpen),dv),dv)));
                H en=HFMA(e,HFMA(HB(lyap_norm),e,cross),energy);
                H rv=HFMA(HB(p->terminal),en,cv);
                HST(echild+i,en);
                HST(cost+i,cv);HST(dval+i,dv);HST(rank+i,rv);
                valid|=(uint64_t)mask<<i;
                if(bit)pos_rank=blend4(mask,pos_rank,rv);else neg_rank=blend4(mask,neg_rank,rv);
            }
            if(bracket){
                H mn=_mm256_min_pd(neg_rank,pos_rank),mx=_mm256_max_pd(neg_rank,pos_rank);
                maxmin=_mm256_max_pd(maxmin,mn);minmax=_mm256_min_pd(minmax,mx);
                unsigned pos=HCMP(pos_rank,neg_rank,_CMP_LT_OQ);
                preferred|=((uint64_t)(pos^15u)<<(16*g+off))|((uint64_t)pos<<(16*g+off+8));
            }
        }
        PEND(0);if(!valid)return 2;
        int keep=k==horizon-1?1:w;
#ifdef SDM7_R5_VERIFY_RANK
        uint64_t expected=check_exact_layer(valid,keep,rank,bits,upper,st,cost,input,k);
#endif
        /* A full beam with a legal child for every parent has 24 minima.
         * The largest minimum and smallest maximum bound the cutoff. */
        double lo=0.,hi=0.;if(bracket){hi=max4(maxmin);lo=min4(minmax);bracket=isfinite(hi)&&PC(preferred)==24&&((preferred&valid)==preferred);}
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
        for(int h=0;h<6;h++){
            int j=4*h,i=16*(h/2)+(j&4);unsigned m=(positive>>j)&15u;
            ST(ep+j,blend4(m,LD(echild+i),LD(echild+i+8)));
            ST(acc+j,blend4(m,LD(cost+i),LD(cost+i+8)));
            ST(ds+j,blend4(m,LD(dval+i),LD(dval+i+8)));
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
#endif
static inline int overlap_dispatch(const sdm7_coeff *c,const sdm7_viability *p,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    if(p->width==24 && __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") &&
       __builtin_cpu_supports("bmi2") && __builtin_cpu_supports("popcnt") && !memcmp(c,&pinned_c,sizeof(*c)) &&
       p->terminal==pinned_p.terminal && p->dcpen==pinned_p.dcpen && p->dc_cap==pinned_p.dc_cap && p->q_cap==pinned_p.q_cap && p->energy_cap==pinned_p.energy_cap &&
       !memcmp(p->L,pinned_p.L,sizeof(p->L)) && !memcmp(p->dc,pinned_p.dc,sizeof(p->dc)))
        return viable_plan_simd(p->horizon,s,x,dc,r,result);
#endif
    return viable_plan_overlap(c,p,s,x,dc,r,result);
}
