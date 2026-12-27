#include "sox_i.h"
/* Bounded stream adapter and baseline-only runtime dispatch. The immutable
 * planners own the search; this file owns input/output lifetime and CPU use. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "dsd_sdm7.h"
#include "sdm7/common/viability.h"
#include "sdm7/common/pinned.inc"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef SDM7_X86_WORKERS
#include <pthread.h>
#include <sched.h>
#endif
#define DECLARE_RUN(t) extern int lsx_##t##_run_overlap(const sdm7_coeff *,const sdm7_viability *,sdm7_state *,const double *,double,int8_t *,size_t,size_t,int,sdm7_stats *)
DECLARE_RUN(portable);
extern int lsx_portable_fp_ok(void);
extern int lsx_sdm7_partial(sdm7_state *,sdm7_stats *,const double *,int8_t *,size_t);
#ifdef SDM7_X86
DECLARE_RUN(avx);
DECLARE_RUN(avx2_fast);
DECLARE_RUN(serial);
#endif
#ifdef SDM7_X86_WORKERS
#define DECLARE_POOL(t) \
extern void *lsx_##t##_r9_spec_create(const int *,int,int,int,int); \
extern void lsx_##t##_r9_spec_destroy(void *); \
extern int lsx_##t##_r9_spec_run(void *,const sdm7_coeff *,const sdm7_viability *,sdm7_state *,const double *,double,int8_t *,size_t,size_t,int,sdm7_stats *)
DECLARE_POOL(weighted);
DECLARE_POOL(stagger);
extern void *lsx_avx2_fast_pool_create(const int *,unsigned);
extern void lsx_avx2_fast_pool_destroy(void *);
extern int lsx_avx2_fast_pool_run(void *,sdm7_state *,const double *,int8_t *,size_t,size_t,int,sdm7_stats *);
#endif
#undef DECLARE_RUN
struct lsx_sdm7_stream {
    sdm7_state state;
    sdm7_stats stats;
    double input[LSX_SDM7_BLOCK+LSX_SDM7_LOOKAHEAD];
    int8_t output[LSX_SDM7_BLOCK];
    size_t input_n,output_pos,output_n;
    unsigned requested,min_workers,max_workers;
    uint64_t calls;
    int tier,ended,error;
#ifdef SDM7_X86_WORKERS
    int cpus[4],pool_cpus[4];
    unsigned ncpus,pool_workers;
    void *pool;
#endif
};
/* CPU builtins include the OSXSAVE/XCR0 admission for AVX and AVX-512.
 * Evaluate every forced tier independently, never infer support from a
 * higher tier's numeric ID. SSE2 is the x86-64 baseline. */
enum { T_PORTABLE, T_AVX, T_AVX2, T_AVX512 };
static unsigned supported_tiers(void)
{
    unsigned mask=1u<<T_PORTABLE;
#ifdef SDM7_X86
    if (__builtin_cpu_supports("avx") && __builtin_cpu_supports("sse3") &&
        __builtin_cpu_supports("ssse3") && __builtin_cpu_supports("sse4.1") &&
        __builtin_cpu_supports("sse4.2") && __builtin_cpu_supports("popcnt")) {
        mask|=1u<<T_AVX;
        if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") &&
            __builtin_cpu_supports("bmi2")) {
            mask|=1u<<T_AVX2;
            if (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq") &&
                __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512vpopcntdq"))
                mask|=1u<<T_AVX512;
        }
    }
#endif
    return mask;
}
#ifdef SDM7_X86_WORKERS
/* Allocate distinct physical cores from the creator's permitted mask. Serial
 * channel routes can reuse the same group; concurrent flows get disjoint ones.
 * Unknown topology or a restricted runtime mask reduces workers, not fidelity. */
static void allocate(lsx_sdm7_stream *p,unsigned lane,unsigned lanes)
{
    cpu_set_t mask,seen;
    int cpus[CPU_SETSIZE],cpu,first;
    unsigned n=0,per;
    char path[128]; FILE *f;
    if (!p->requested || sched_getaffinity(0,sizeof(mask),&mask)) return;
    CPU_ZERO(&seen);
    for (cpu=0;cpu<CPU_SETSIZE;++cpu) if (CPU_ISSET(cpu,&mask)) {
        snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list",cpu);
        f=fopen(path,"r"); if (!f) return;
        int ok=fscanf(f,"%d",&first); fclose(f);
        if (ok!=1 || first<0 || first>=CPU_SETSIZE) return;
        if (!CPU_ISSET(first,&seen)) {CPU_SET(first,&seen);cpus[n++]=cpu;}
    }
    per=n/lanes;
    if (per>p->requested+1) per=p->requested+1;
    if (per<2) return;
    for (unsigned i=0;i<per;++i) p->cpus[i]=cpus[lane*per+i];
    p->ncpus=per;
}
static void destroy_pool(lsx_sdm7_stream *p)
{
    if (p->pool) {
        if (p->tier==T_AVX2) lsx_avx2_fast_pool_destroy(p->pool);
        else if (p->pool_workers==1) lsx_weighted_r9_spec_destroy(p->pool);
        else lsx_stagger_r9_spec_destroy(p->pool);
    }
    p->pool=NULL;p->pool_workers=0;
}
#endif
int lsx_sdm7_stream_create(unsigned workers,unsigned channel,unsigned channels,lsx_sdm7_stream **out)
{
    const char *force=getenv("SOX_DSD_SDM7_BACKEND");
    unsigned mask=supported_tiers();
    int tier=T_AVX512;
    while (!(mask&(1u<<tier))) --tier;
    lsx_sdm7_stream *p;
    if (!out) return LSX_SDM7_ARGUMENT;
    *out=NULL;
    if (workers>3 || !channels || channel>=channels) return LSX_SDM7_ARGUMENT;
    if (force && strcmp(force,"auto")) {
        if (!strcmp(force,"scalar") || !strcmp(force,"portable")) tier=T_PORTABLE;
        else if (!strcmp(force,"avx")) tier=T_AVX;
        else if (!strcmp(force,"avx2")) tier=T_AVX2;
        else if (!strcmp(force,"avx512")) tier=T_AVX512;
        else return LSX_SDM7_ARGUMENT;
        if (!(mask&(1u<<tier))) return LSX_SDM7_ARGUMENT;
    }
    p=lsx_dsd_calloc(1,sizeof(*p)); if (!p) return LSX_SDM7_RESOURCE;
    p->tier=tier;p->requested=workers;
#ifdef SDM7_X86_WORKERS
    if (tier==T_AVX512) allocate(p,channel,channels);
#endif
    *out=p;return 0;
}
void lsx_sdm7_stream_destroy(lsx_sdm7_stream *p)
{
    if (!p) return;
#ifdef SDM7_X86_WORKERS
    destroy_pool(p);
#endif
    lsx_dsd_free(p);
}
void lsx_sdm7_stream_handoff(lsx_sdm7_stream *next,lsx_sdm7_stream *previous)
{
#ifdef SDM7_X86_WORKERS
    if (!next || !previous || next==previous || !previous->pool) return;
    /* Both pool implementations drain speculative work before returning.
     * Only a serial coordinator may call this at a completed lane boundary.
     * Incompatible allocation must retire the previous pool before the
     * next lane can allocate one; never import its worker admission. */
    if (next->pool || next->tier!=previous->tier || next->ncpus<2 ||
        next->ncpus!=previous->ncpus ||
        memcmp(next->cpus,previous->cpus,next->ncpus*sizeof(*next->cpus))) {
        destroy_pool(previous);
        return;
    }
    next->pool=previous->pool;
    next->pool_workers=previous->pool_workers;
    memcpy(next->pool_cpus,previous->pool_cpus,sizeof(next->pool_cpus));
    previous->pool=NULL;
    previous->pool_workers=0;
#else
    (void)next;(void)previous;
#endif
}
/* Checkpoint admission is based on immutable worker allocation, not
 * observed past utilization or the requested count. No live worker ownership
 * may enter a value snapshot. Preserve the request and telemetry verbatim. */
size_t lsx_sdm7_stream_checkpoint_bytes(void)
{return sizeof(lsx_sdm7_stream);}
int lsx_sdm7_stream_checkpoint_safe(const lsx_sdm7_stream *p)
{
    if (!p) return 0;
#ifdef SDM7_X86_WORKERS
    /* ncpus is fixed during creation; no later call can allocate new CPUs.
     * Only a stream with at least two admitted CPUs can create a pool. */
    return p->ncpus<2 && !p->pool && !p->pool_workers;
#else
    return 1;
#endif
}
int lsx_sdm7_stream_save(const lsx_sdm7_stream *p, lsx_sdm7_stream **backup)
{
    if (!backup || !lsx_sdm7_stream_checkpoint_safe(p)) return 0;
    if (!*backup && !(*backup=lsx_dsd_malloc(sizeof(**backup)))) return 0;
    memcpy(*backup,p,sizeof(*p));
    return 1;
}
void lsx_sdm7_stream_restore(lsx_sdm7_stream *p, const lsx_sdm7_stream *backup)
{
    memcpy(p,backup,sizeof(*p));
}
size_t lsx_sdm7_stream_pending(const lsx_sdm7_stream *p)
{return p && !p->error?p->output_n-p->output_pos:0;}

size_t lsx_sdm7_stream_space(const lsx_sdm7_stream *p)
{return p && !p->ended && !p->error ? LSX_SDM7_BLOCK+LSX_SDM7_LOOKAHEAD-p->input_n:0;}
int lsx_sdm7_stream_push(lsx_sdm7_stream *p,const double *in,size_t *n)
{
    size_t take;
    if (!p || !n) return LSX_SDM7_ARGUMENT;
    take=*n;*n=0;
    if (p->error) return p->error;
    if (p->ended || (take && !in)) return p->error=LSX_SDM7_ARGUMENT;
    if (take>lsx_sdm7_stream_space(p)) take=lsx_sdm7_stream_space(p);
    for (size_t i=0;i<take;++i)
        if (!isfinite(in[i]) || fabs(in[i])>.5) return p->error=-1;
    if (take) memcpy(p->input+p->input_n,in,take*sizeof(*in));
    p->input_n+=take;*n=take;return 0;
}
int lsx_sdm7_stream_end(lsx_sdm7_stream *p)
{
    if (!p) return LSX_SDM7_ARGUMENT;
    if (p->error) return p->error;
    p->ended=1;return 0;
}
static int commit(lsx_sdm7_stream *p,size_t n,unsigned *actual)
{
    *actual=0;
    if (!lsx_portable_fp_ok()) return LSX_SDM7_ENV;
    if (n<64) return lsx_sdm7_partial(&p->state,&p->stats,p->input,p->output,n);
#ifdef SDM7_X86_WORKERS
    if ((p->tier==T_AVX512 || p->tier==T_AVX2) && p->ncpus && n>=128) {
        cpu_set_t mask,pin;
        int cpus[4],old,rc;
        unsigned count=0;
        if (sched_getaffinity(0,sizeof(mask),&mask)) return LSX_SDM7_ENV;
        for (unsigned i=0;i<p->ncpus;++i) if (CPU_ISSET(p->cpus[i],&mask)) cpus[count++]=p->cpus[i];
        if (count>1) {
            if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,&old)) return LSX_SDM7_ENV;
            CPU_ZERO(&pin);CPU_SET(cpus[0],&pin);
            if (sched_setaffinity(0,sizeof(pin),&pin)) {
                pthread_setcancelstate(old,NULL);return LSX_SDM7_ENV;
            }
            if (!p->pool || p->pool_workers!=count-1 || memcmp(cpus,p->pool_cpus,count*sizeof(*cpus))) {
                destroy_pool(p);
                memcpy(p->pool_cpus,cpus,count*sizeof(*cpus));
                p->pool_workers=count-1;
                if (p->tier==T_AVX2) p->pool=lsx_avx2_fast_pool_create(cpus,count);
                else if (count==2) p->pool=lsx_weighted_r9_spec_create(cpus,2,80,80,0);
                else p->pool=lsx_stagger_r9_spec_create(cpus,(int)count,count==3?80:76,count==3?80:96,0);
            }
            if (!p->pool) rc=LSX_SDM7_RESOURCE;
            else {
                *actual=count-1;
                if (p->tier==T_AVX2) rc=lsx_avx2_fast_pool_run(p->pool,&p->state,p->input,p->output,n,p->input_n,p->ended,&p->stats);
                else if (count==2) rc=lsx_weighted_r9_spec_run(p->pool,&pinned_c,&pinned_p,&p->state,p->input,0.,p->output,n,p->input_n,p->ended,&p->stats);
                else rc=lsx_stagger_r9_spec_run(p->pool,&pinned_c,&pinned_p,&p->state,p->input,0.,p->output,n,p->input_n,p->ended,&p->stats);
            }
            if (sched_setaffinity(0,sizeof(mask),&mask)) rc=LSX_SDM7_ENV;
            pthread_setcancelstate(old,NULL);return rc;
        }
    }
#endif
#ifdef SDM7_X86
    if (p->tier==T_AVX512) return lsx_serial_run_overlap(&pinned_c,&pinned_p,&p->state,p->input,0.,p->output,n,p->input_n,p->ended,&p->stats);
    if (p->tier==T_AVX2) return lsx_avx2_fast_run_overlap(&pinned_c,&pinned_p,&p->state,p->input,0.,p->output,n,p->input_n,p->ended,&p->stats);
    if (p->tier==T_AVX) return lsx_avx_run_overlap(&pinned_c,&pinned_p,&p->state,p->input,0.,p->output,n,p->input_n,p->ended,&p->stats);
#endif
    return lsx_portable_run_overlap(&pinned_c,&pinned_p,&p->state,p->input,0.,p->output,n,p->input_n,p->ended,&p->stats);
}
int lsx_sdm7_stream_read(lsx_sdm7_stream *p,int8_t *out,size_t *n)
{
    size_t capacity,produced=0;
    if (!p || !n) return LSX_SDM7_ARGUMENT;
    capacity=*n;*n=0;
    if (p->error) return p->error;
    if (capacity && !out) return p->error=LSX_SDM7_ARGUMENT;
    while (produced<capacity) {
        if (p->output_pos<p->output_n) {
            size_t take=p->output_n-p->output_pos;
            if (take>capacity-produced) take=capacity-produced;
            memcpy(out+produced,p->output+p->output_pos,take);
            p->output_pos+=take;produced+=take;continue;
        }
        p->output_pos=p->output_n=0;
        if (p->input_n!=LSX_SDM7_BLOCK+LSX_SDM7_LOOKAHEAD && (!p->ended || !p->input_n)) break;
        size_t count=p->ended?(p->input_n/64)*64:LSX_SDM7_BLOCK;
        unsigned actual; int rc;
        if (count>LSX_SDM7_BLOCK) count=LSX_SDM7_BLOCK;
        if (!count) count=p->input_n;
        rc=commit(p,count,&actual);
        if (rc) return p->error=rc;
        if (count>=128) {
            if (!p->calls || actual<p->min_workers) p->min_workers=actual;
            if (actual>p->max_workers) p->max_workers=actual;
            ++p->calls;
        }
        p->output_n=count;p->input_n-=count;
        memmove(p->input,p->input+count,p->input_n*sizeof(*p->input));
    }
    *n=produced;return 0;
}
int lsx_sdm7_stream_done(const lsx_sdm7_stream *p)
{return p && p->ended && !p->error && !p->input_n && p->output_n==p->output_pos;}
const char *lsx_sdm7_stream_backend(const lsx_sdm7_stream *p)
{return !p?NULL:p->tier==T_AVX512?"sdm7-avx512":p->tier==T_AVX2?"sdm7-avx2":p->tier==T_AVX?"sdm7-avx":"sdm7-portable";}
void lsx_sdm7_stream_state(const lsx_sdm7_stream *p,sdm7_state *s,sdm7_stats *r)
{if (p) {if (s) *s=p->state;if (r) *r=p->stats;}}
void lsx_sdm7_stream_workers(const lsx_sdm7_stream *p,unsigned *lo,unsigned *hi,uint64_t *calls)
{*lo=p->min_workers;*hi=p->max_workers;*calls=p->calls;}
