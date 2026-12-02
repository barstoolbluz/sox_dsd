#include "sdm7.h"
#include "predict.h"
#include "block.h"
#include <math.h>
#include <stdio.h>
#include <float.h>
#include <fenv.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif
#if FLT_RADIX != 2 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || FLT_EVAL_METHOD != 0
#error binary64 arithmetic required
#endif
int sdm7_fp_ok(void) {
    if (fegetround()!=FE_TONEAREST) return 0;
#if defined(__SSE2__)
    if (_mm_getcsr() & ((1u<<15)|(3u<<13)|(1u<<6))) return 0;
#elif defined(__aarch64__)
    uint64_t fpcr; __asm__ volatile("mrs %0, fpcr":"=r"(fpcr));
    if (fpcr & ((1ull<<24)|(1ull<<19)|(1ull<<0))) return 0;
#else
    volatile double tiny=DBL_MIN, half=.5;
    if (tiny*half==0.) return 0;
#endif
    return 1;
}
/* Transposed DF-II cascade: NTF has feedthrough 1. Sum of prior section
 * states is strictly causal feedback. y - x = NTF * e, e=y-q. */
static inline double quantizer_input(const double s[7],double x) { return x+(((s[0]+s[1])+s[3])+s[5]); }
static inline int advance(const sdm7_coeff *c, double s[7], double q, int y, double *q0, double *e0) {
    double e=(double)y-q, u=e, v=u+s[0];
    s[0]=c->c[0][0]*u-c->c[0][2]*v;
    u=v;
    for (int i=1;i<4;i++) {
        int j=2*i-1;
        v=u+s[j];
        double a=(c->c[i][0]*u-c->c[i][2]*v)+s[j+1];
        double b=c->c[i][1]*u-c->c[i][3]*v;
        s[j]=a; s[j+1]=b; u=v;
    }
    *q0=q; *e0=e; return y;
}
static inline int decision(const sdm7_predict *p,const double s[7],double x,double q) {
    if(!p) return q>=0.?1:-1;
    double h[SDM7_HMAX],lo[16],hi[16];
    int n=p->horizon,nl=n/2,nh=n-nl;
    for(int i=0;i<n;i++){double v=p->linear[i][7]*x;for(int j=0;j<7;j++)v=v+p->linear[i][j]*s[j];h[i]=v;}
    lo[0]=0.;hi[0]=0.;
    /* bit 0 of path index is final decision, first decision is high bit */
    for(int k=0;k<nl;k++){double v=h[n-1-k];for(int j=0;j<(1<<k);j++){double a=lo[j];lo[j]=a-v;lo[j+(1<<k)]=a+v;}}
    for(int k=0;k<nh;k++){double v=h[nh-1-k];for(int j=0;j<(1<<k);j++){double a=hi[j];hi[j]=a-v;hi[j+(1<<k)]=a+v;}}
    double best[2]={DBL_MAX,DBL_MAX};
    for(int i=0;i<(1<<nh);i++){int b=i>=(1<<(nh-1));for(int j=0;j<(1<<nl);j++){double v=(p->cost[(i<<nl)+j]+lo[j])+hi[i];if(v<best[b])best[b]=v;}}
    return best[0]<best[1]?-1:best[1]<best[0]?1:q>=0.?1:-1;
}
static inline int step(const sdm7_coeff *c,const sdm7_predict *p,double s[7],double x,double *q0,double *e0) {
    double q=quantizer_input(s,x);int y=decision(p,s,x,q);return advance(c,s,q,y,q0,e0);
}
static inline int observe(const double s[7],double q,double e,int y,sdm7_stats *r){
        r->samples++;r->ones+=(y>0);
        r->history=((r->history<<1)|(y>0))&0xfffffffU;
        if(r->samples>=28){unsigned k=__builtin_popcount(r->history); if(k<4||k>24)r->population_violations++;}
        if(!isfinite(q)||!isfinite(e)){r->nonfinite++;return 1;}
        if(fabs(q)>r->peak_q)r->peak_q=fabs(q);
        if(fabs(e)>r->peak_e)r->peak_e=fabs(e);
        /* Conservative explicit screen, not a state clamp. Error-feedback
         * quantizer overload at |q|>2 permits |e|>1. Track it separately. */
        if(fabs(q)>2.)r->excursion++;
        for(int j=0;j<7;j++){
            double z=fabs(s[j]);if(!isfinite(z)){r->nonfinite++;return 1;}
            if(z>r->peak[j])r->peak[j]=z;
        }
    return 0;
}
static int run(const sdm7_coeff *c,const sdm7_predict *p, sdm7_state *st, const double *x, double dc,
             int8_t *out, size_t n, sdm7_stats *r) {
    if (!c || !st || !r || !sdm7_fp_ok() || (!x && (!isfinite(dc)||fabs(dc)>.5))) return -1;
    for(size_t i=0;i<n;i++) {
        double a=x?x[i]:dc;
        if(!isfinite(a)||fabs(a)>.5) return -1;
        double q,e; int y=step(c,p,st->s,a,&q,&e);
        if(out)out[i]=(int8_t)y;
        if(observe(st->s,q,e,y,r))return 1;
    }
    return 0;
}
int sdm7_run(const sdm7_coeff *c, sdm7_state *st, const double *x, double dc,int8_t *out,size_t n,sdm7_stats *r){return run(c,NULL,st,x,dc,out,n,r);}
int sdm7_run_predict(const sdm7_coeff *c,const sdm7_predict *p,sdm7_state *st,const double *x,double dc,int8_t *out,size_t n,sdm7_stats *r){if(!p||p->horizon<2||p->horizon>SDM7_HMAX)return -1;return run(c,p,st,x,dc,out,n,r);}
void sdm7_encode(const sdm7_coeff *c, sdm7_state *st, const double *x, double dc, int8_t *out, size_t n) {
    for(size_t i=0;i<n;i++) {double q,e;int y=step(c,NULL,st->s,x?x[i]:dc,&q,&e);if(out)out[i]=(int8_t)y;}
}
void sdm7_encode_predict(const sdm7_coeff *c,const sdm7_predict *p,sdm7_state *st,const double *x,double dc,int8_t *out,size_t n){
    for(size_t i=0;i<n;i++){double q,e;int y=step(c,p,st->s,x?x[i]:dc,&q,&e);if(out)out[i]=(int8_t)y;}
}

/* Fixed-width M-algorithm on the lower triangular least-squares factor.
 * At a prefix, all included rows have determined residual; later rows do
 * not enter the ranking. Deterministic ties use lower unsigned path code.
 * Beam pruning is part of the declared controller, never a guard override. */
typedef struct {double cost;uint32_t bits;} path;
static int block_decision(const sdm7_block *p,const double s[7],const double *x,double dc,uint32_t *result){
    int h=p->horizon,w=p->width,n=1;
    path a[SDM7_WMAX],b[SDM7_WMAX];a[0]=(path){0.,0};
    double target[SDM7_BMAX],integral=0.;
    for(int j=0;j<7;j++)integral=integral+p->dc[j]*s[j];
    for(int k=0;k<h;k++){
        double v=0.;for(int j=0;j<7;j++)v=v+p->state[k][j]*s[j];
        for(int j=0;j<h;j++)v=v+p->input[k][j]*(x?x[j]:dc);
        target[k]=v;
    }
    for(int k=0;k<h;k++){
        int nb=0;integral=integral-(x?x[k]:dc);
        for(int i=0;i<n;i++){
            double v=target[k];uint32_t bits=a[i].bits;
            for(int j=0;j<k;j++)v=v+((bits>>j)&1u?p->R[k][j]:-p->R[k][j]);
            for(int bit=0;bit<2;bit++){
                double z=v+(bit?p->R[k][k]:-p->R[k][k]);path cand={a[i].cost+z*z,bits|((uint32_t)bit<<k)};
                if(p->dc_cap>0.&&fabs(integral+2.*__builtin_popcount(cand.bits)-(k+1))>p->dc_cap)continue;
                int j=nb;
                if(j==w){if(cand.cost>b[j-1].cost||(cand.cost==b[j-1].cost&&cand.bits>=b[j-1].bits))continue;j--;}
                else nb++;
                while(j>0&&(cand.cost<b[j-1].cost||(cand.cost==b[j-1].cost&&cand.bits<b[j-1].bits))){b[j]=b[j-1];j--;}
                b[j]=cand;
            }
        }
        if(!nb)return 2;
        n=nb;for(int i=0;i<n;i++)a[i]=b[i];
    }
    *result=a[0].bits;return 0;
}
int sdm7_run_block(const sdm7_coeff *c,const sdm7_block *p,sdm7_state *st,const double *x,double dc,int8_t *out,size_t n,sdm7_stats *r){
    if(!c||!p||!st||!r||!sdm7_fp_ok()||p->horizon<2||p->horizon>SDM7_BMAX||p->width<1||p->width>SDM7_WMAX||n%(size_t)p->horizon||(!x&&(!isfinite(dc)||fabs(dc)>.5)))return -1;
    for(size_t i=0;i<n;i+=(size_t)p->horizon){
        if(x)for(int j=0;j<p->horizon;j++)if(!isfinite(x[i+j])||fabs(x[i+j])>.5)return -1;
        uint32_t bits;int rc=block_decision(p,st->s,x?x+i:NULL,dc,&bits);if(rc)return rc;
        for(int j=0;j<p->horizon;j++){
            double q=quantizer_input(st->s,x?x[i+j]:dc),e;int y=(bits>>j)&1u?1:-1;
            advance(c,st->s,q,y,&q,&e);if(out)out[i+j]=(int8_t)y;
            if(observe(st->s,q,e,y,r))return 1;
        }
    }
    return 0;
}

#include "viability.h"
#ifndef SDM7_VIABILITY_FAST
typedef struct {double s[7], cumulative, rank, dc;uint64_t bits;uint32_t history;} vpath;
static inline double potential(const sdm7_viability *p,const double s[7]){
    double v=0.;
    for(int j=0;j<7;j++){
        double a=0.;for(int k=j;k<7;k++)a=a+p->L[j][k]*s[k];
        v=v+a*a;
    }
    return v;
}
static inline int precedes(const vpath *a,const vpath *b){return a->rank<b->rank||(a->rank==b->rank&&a->bits<b->bits);}
static int viable_plan(const sdm7_coeff *c,const sdm7_viability *p,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
    vpath a[VMAX_W],b[VMAX_W];a[0]=(vpath){.cumulative=0.,.rank=0.,.dc=0.,.bits=0,.history=r->history};
    for(int j=0;j<7;j++){a[0].s[j]=s[j];a[0].dc=a[0].dc+p->dc[j]*s[j];}
    int n=1,w=p->width;
    for(int k=0;k<p->horizon;k++){
        int nb=0;double input=x?x[k]:dc;
        for(int i=0;i<n;i++){
            double q=quantizer_input(a[i].s,input);
            if(!isfinite(q)||fabs(q)>p->q_cap)continue;
            for(int bit=0;bit<2;bit++){
                int y=bit?1:-1;uint32_t hist=((a[i].history<<1)|(uint32_t)bit)&0xfffffffU;
                if(r->samples+(uint64_t)k>=27){unsigned pop=__builtin_popcount(hist);if(pop<4||pop>24)continue;}
                double d=a[i].dc+((double)y-input);if(p->dc_cap>0.&&fabs(d)>p->dc_cap)continue;
                vpath v=a[i];double q0,e;advance(c,v.s,q,y,&q0,&e);
                double energy=potential(p,v.s);
                if(!isfinite(energy)||(p->energy_cap>0.&&energy>p->energy_cap))continue;
                v.cumulative=a[i].cumulative+(e*e+p->dcpen*d*d);
                v.rank=v.cumulative+p->terminal*energy;
                v.dc=d;v.history=hist;v.bits=a[i].bits|((uint64_t)bit<<k);
                if(!isfinite(v.rank))continue;
                int j=nb;
                if(j==w){if(!precedes(&v,&b[j-1]))continue;j--;}
                else nb++;
                while(j>0&&precedes(&v,&b[j-1])){b[j]=b[j-1];j--;}
                b[j]=v;
            }
        }
        if(!nb)return 2;
        n=nb;for(int i=0;i<n;i++)a[i]=b[i];
    }
    *result=a[0].bits;return 0;
}
#else
#include "viability_fast.inc"
#define viable_plan viable_plan_fast
#endif
int sdm7_run_viability(const sdm7_coeff *c,const sdm7_viability *p,sdm7_state *st,const double *x,double dc,int8_t *out,size_t n,sdm7_stats *r){
    if(!c||!p||!st||!r||!sdm7_fp_ok()||p->horizon<1||p->horizon>VMAX_H||p->width<1||p->width>VMAX_W||n%(size_t)p->horizon||(!x&&(!isfinite(dc)||fabs(dc)>.5))||!isfinite(p->q_cap)||p->q_cap<=0.)return -1;
    for(size_t i=0;i<n;i+=(size_t)p->horizon){
        if(x)for(int j=0;j<p->horizon;j++)if(!isfinite(x[i+j])||fabs(x[i+j])>.5)return -1;
        uint64_t bits;int rc=viable_plan(c,p,st->s,x?x+i:NULL,dc,r,&bits);if(rc)return rc;
        for(int j=0;j<p->horizon;j++){
            double q=quantizer_input(st->s,x?x[i+j]:dc),e;int y=(bits>>j)&1u?1:-1;
            advance(c,st->s,q,y,&q,&e);if(out)out[i+j]=(int8_t)y;
            if(observe(st->s,q,e,y,r))return 1;
        }
    }
    return 0;
}

/* R3 experimental receding-horizon planner. Commit 64 bits after checking
 * 64..128 input samples. Caller supplies actual future input, not a DC-only
 * substitute. End-of-stream explicitly permits shortened final lookahead.
 * No override, retained-output fallback or state reset. Failure is atomic
 * at the next uncommitted 64-sample block. */
#include "overlap.inc"
#ifdef SDM7_OVERLAP_SIMD
#include "overlap_simd.inc"
#endif
int sdm7_run_overlap(const sdm7_coeff *c,const sdm7_viability *p,sdm7_state *st,
    const double *x,double dc,int8_t *out,size_t n,size_t available,int final,sdm7_stats *r){
    if(!c||!p||!st||!r||!sdm7_fp_ok()||p->horizon<64||p->horizon>128||p->width<1||p->width>VMAX_W||n%64||(!x&&(!isfinite(dc)||fabs(dc)>.5))||!isfinite(p->q_cap)||p->q_cap<=0.||available<n||(!final&&x&&available-n<(size_t)(p->horizon-64)))return -1;
#ifdef SDM7_OVERLAP_SIMD
    r10_policy policy={0,0};
#endif
    for(size_t i=0;i<n;i+=64){
        sdm7_viability local=*p;
        if(x&&available-i<(size_t)p->horizon)local.horizon=(int)(available-i);
        if(x)for(int j=0;j<local.horizon;j++)if(!isfinite(x[i+j])||fabs(x[i+j])>.5)return -1;
        uint64_t bits;
#ifdef SDM7_OVERLAP_SIMD
        int rc=r10_overlap_adaptive(c,&local,st->s,x?x+i:NULL,dc,r,&bits,&policy);
#else
        int rc=viable_plan_overlap(c,&local,st->s,x?x+i:NULL,dc,r,&bits);
#endif
        if(rc)return rc;
        for(int j=0;j<64;j++){
            double q=quantizer_input(st->s,x?x[i+j]:dc),e;int y=(bits>>j)&1u?1:-1;
            advance(c,st->s,q,y,&q,&e);if(out)out[i+j]=(int8_t)y;
            if(observe(st->s,q,e,y,r))return 1;
        }
    }
    return 0;
}
