/* Provisional AVX2 prefix speculation. Unlike a resumable AVX-512 frontier,
 * each worker solves the next block independently. Only an exact committed
 * prefix and matching root may supply its result. One bounded wave per block. */
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>

typedef struct avx2_pool avx2_pool;
typedef struct {
    avx2_pool *pool;
    pthread_t thread;
    int cpu, pending, done, rc;
    atomic_int cancel;
    uint64_t prefix, result;
    sdm7_state root;
    sdm7_stats stats;
} avx2_slot;
struct avx2_pool {
    pthread_mutex_t mutex;
    pthread_cond_t cv;
    unsigned count, ready, failed, stop, active;
    avx2_slot slots[3];
    sdm7_state root;
    sdm7_stats stats;
    double input[192]; /* current committed prefix + next complete horizon */
    int horizon;
};

static void *avx2_worker(void *opaque)
{
    avx2_slot *slot=opaque;
    avx2_pool *pool=slot->pool;
    cpu_set_t mask;
    CPU_ZERO(&mask);CPU_SET(slot->cpu,&mask);
    int failed=pthread_setaffinity_np(pthread_self(),sizeof(mask),&mask)!=0 || !sdm7_fp_ok();
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,NULL);
    pthread_mutex_lock(&pool->mutex);
    pool->failed|=failed;++pool->ready;pthread_cond_broadcast(&pool->cv);
    while(!pool->stop){
        while(!pool->stop && !slot->pending)pthread_cond_wait(&pool->cv,&pool->mutex);
        if(pool->stop)break;
        slot->pending=0;
        pthread_mutex_unlock(&pool->mutex);
        slot->root=pool->root;slot->stats=pool->stats;
        int rc=sdm7_fp_ok()?0:-1;
        for(int k=0;!rc && k<64;++k){
            double q=quantizer_input(slot->root.s,pool->input[k]),e;
            int y=(slot->prefix>>k)&1u?1:-1;
            advance(&pinned_c,slot->root.s,q,y,&q,&e);
            rc=observe(slot->root.s,q,e,y,&slot->stats);
        }
        if(!rc)rc=plan_fast(pool->horizon,slot->root.s,pool->input+64,0.,&slot->stats,&slot->result,NULL,NULL,&slot->cancel);
        pthread_mutex_lock(&pool->mutex);
        slot->rc=rc;slot->done=1;pthread_cond_broadcast(&pool->cv);
    }
    pthread_mutex_unlock(&pool->mutex);
    return NULL;
}

void *lsx_avx2_fast_pool_create(const int *cpus,unsigned count)
{
    if(!cpus || count<2 || count>4 || !sdm7_fp_ok())return NULL;
    for(unsigned i=0;i<count;++i){
        if(cpus[i]<0 || cpus[i]>=CPU_SETSIZE)return NULL;
        for(unsigned j=0;j<i;++j)if(cpus[i]==cpus[j])return NULL;
    }
    avx2_pool *pool=calloc(1,sizeof(*pool));
    if(!pool)return NULL;
    if(pthread_mutex_init(&pool->mutex,NULL)){free(pool);return NULL;}
    if(pthread_cond_init(&pool->cv,NULL)){pthread_mutex_destroy(&pool->mutex);free(pool);return NULL;}
    for(unsigned i=0;i<count-1;++i){
        avx2_slot *slot=&pool->slots[i];slot->cpu=cpus[i+1];slot->pool=pool;
        atomic_init(&slot->cancel,0);
        if(pthread_create(&slot->thread,NULL,avx2_worker,slot))break;
        ++pool->count;
    }
    pthread_mutex_lock(&pool->mutex);
    while(pool->ready<pool->count)pthread_cond_wait(&pool->cv,&pool->mutex);
    if(pool->count==count-1 && !pool->failed){pthread_mutex_unlock(&pool->mutex);return pool;}
    pool->stop=1;pthread_cond_broadcast(&pool->cv);pthread_mutex_unlock(&pool->mutex);
    for(unsigned i=0;i<pool->count;++i)pthread_join(pool->slots[i].thread,NULL);
    pthread_cond_destroy(&pool->cv);pthread_mutex_destroy(&pool->mutex);free(pool);return NULL;
}

void lsx_avx2_fast_pool_destroy(void *opaque)
{
    avx2_pool *pool=opaque;
    if(!pool)return;
    pthread_mutex_lock(&pool->mutex);pool->stop=1;
    for(unsigned i=0;i<pool->active;++i)atomic_store_explicit(&pool->slots[i].cancel,1,memory_order_relaxed);
    pthread_cond_broadcast(&pool->cv);pthread_mutex_unlock(&pool->mutex);
    for(unsigned i=0;i<pool->count;++i)pthread_join(pool->slots[i].thread,NULL);
    pthread_cond_destroy(&pool->cv);pthread_mutex_destroy(&pool->mutex);free(pool);
}

static void avx2_launch(void *opaque,const uint64_t *prefix,unsigned count)
{
    avx2_pool *pool=opaque;
    pthread_mutex_lock(&pool->mutex);
    pool->active=count<pool->count?count:pool->count;
    for(unsigned i=0;i<pool->active;++i){
        avx2_slot *slot=&pool->slots[i];slot->prefix=prefix[i];slot->done=0;slot->pending=1;
        atomic_store_explicit(&slot->cancel,0,memory_order_relaxed);
    }
    pthread_cond_broadcast(&pool->cv);pthread_mutex_unlock(&pool->mutex);
}

/* Drain one wave before its input/root storage can be reused. On a hit,
 * wait only for the actual prefix; cancel every other job. The caller
 * commits only after this function confirms the replayed root identity. */
static int avx2_collect(avx2_pool *pool,int accept,uint64_t prefix,const sdm7_state *state,const sdm7_stats *stats,uint64_t *result,int *hit)
{
    avx2_slot *winner=NULL;
    int rc=0;
    *hit=0;
    pthread_mutex_lock(&pool->mutex);
    for(unsigned i=0;i<pool->active;++i){
        avx2_slot *slot=&pool->slots[i];
        if(accept && slot->prefix==prefix)winner=slot;
        else atomic_store_explicit(&slot->cancel,1,memory_order_relaxed);
    }
    for(unsigned i=0;i<pool->active;++i){
        avx2_slot *slot=&pool->slots[i];
        while(!slot->done)pthread_cond_wait(&pool->cv,&pool->mutex);
        if(slot->rc==-1)rc=-1; /* FP environment failure, even on a miss */
    }
    if(winner && !rc){
        *hit=1;
        if(memcmp(&winner->root,state,sizeof(*state)) || winner->stats.samples!=stats->samples || winner->stats.history!=stats->history)rc=-1;
        else{rc=winner->rc;if(!rc)*result=winner->result;}
    }
    pool->active=0;pthread_mutex_unlock(&pool->mutex);return rc;
}

int lsx_avx2_fast_pool_run(void *opaque,sdm7_state *state,const double *x,int8_t *out,size_t n,size_t available,int final,sdm7_stats *stats)
{
    avx2_pool *pool=opaque;
    if(!pool || !state || !x || !out || !stats || !sdm7_fp_ok() || n%64 || available<n || (!final && available-n<64))return -1;
    for(size_t i=0;i<available;++i)if(!isfinite(x[i]) || fabs(x[i])>.5)return -1;
    uint64_t bits=0;int cached=0;
    for(size_t i=0;i<n;i+=64){
        int horizon=available-i<128?(int)(available-i):128;
        int speculate=!cached && i+64<n && horizon>=72;
        if(speculate){
            pool->root=*state;pool->stats=*stats;
            pool->horizon=available-i-64<128?(int)(available-i-64):128;
            memcpy(pool->input,x+i,(64+(size_t)pool->horizon)*sizeof(*x));
        }
        int rc=cached?0:plan_fast(horizon,state->s,x+i,0.,stats,&bits,speculate?avx2_launch:NULL,pool,NULL);
        cached=0;
        uint64_t committed=bits;
        if(!rc)for(int k=0;k<64;++k){
            double q=quantizer_input(state->s,x[i+k]),e;
            int y=(committed>>k)&1u?1:-1;
            advance(&pinned_c,state->s,q,y,&q,&e);
            out[i+k]=(int8_t)y;
            rc=observe(state->s,q,e,y,stats);if(rc)break;
        }
        if(pool->active){
            int next=avx2_collect(pool,!rc,committed,state,stats,&bits,&cached);
            if(!rc)rc=next;
        }
        if(rc)return rc;
    }
    return 0;
}
