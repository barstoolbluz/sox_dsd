/* Worker team for the native binary64 runners; see dsd_team.h. */
#ifdef HAVE_CONFIG_H
#include "soxconfig.h"
#endif
#include "sox_i.h"
#include "dsd_team.h"
#include "pcm_f64.h"

unsigned lsx_dsd_team_threads(void)
{
#if defined(HAVE_OPENMP) && !defined(_WIN32)
  int n;
  if (!sox_globals.use_threads) return 1;
  /* The same limits as the effect-flow teams in effects.c. */
  n=min(omp_get_max_threads(),omp_get_num_procs());
  n=min(n,omp_get_thread_limit());
  return n>1?(unsigned)n:1;
#else
  return 1;
#endif
}

#if defined(HAVE_OPENMP) && !defined(_WIN32)
#include <pthread.h>
#include <signal.h>

/* Fixed worker stack. The deepest task is a predictive controller call;
 * its large tables are static or stream-owned. */
#define TEAM_STACK ((size_t)1024*1024)
/* Ledger charge per worker: the stack, its guard, thread-local storage and
 * the allocator arena. The same allowance as the other opt-in workers. */
#define TEAM_WORKER_CHARGE (UINT64_C(8)*1024*1024)
#define TEAM_MAX 1024u

struct lsx_dsd_team {
  pthread_mutex_t lock;
  pthread_cond_t work, idle;
  lsx_dsd_team_job *head;      /* jobs that still have tasks to claim */
  unsigned workers, started;
  int stop, unfit;
  uint64_t charge;
  pthread_t thread[];
};

/* Called with the lock held and head set. */
static lsx_dsd_team_job *claim(lsx_dsd_team *t,unsigned *index)
{
  lsx_dsd_team_job *j=t->head;
  *index=j->next++;
  if (j->next==j->tasks) t->head=j->link;
  return j;
}

static void *worker(void *opaque)
{
  lsx_dsd_team *t=opaque;
  const int fit=pcm_f64_check_dsp_env()==PCM_F64_OK;
  pthread_mutex_lock(&t->lock);
  ++t->started;
  if (!fit) t->unfit=1;
  pthread_cond_signal(&t->idle);
  while (!t->stop) {
    lsx_dsd_team_job *j;
    unsigned i;
    if (!t->head) {pthread_cond_wait(&t->work,&t->lock);continue;}
    j=claim(t,&i);
    pthread_mutex_unlock(&t->lock);
    j->task(j->context,i);
    pthread_mutex_lock(&t->lock);
    if (++j->finished==j->tasks) pthread_cond_broadcast(&t->idle);
  }
  pthread_mutex_unlock(&t->lock);
  return NULL;
}

lsx_dsd_team *lsx_dsd_team_create(unsigned threads)
{
  lsx_dsd_team *t;
  pthread_attr_t attr;
  sigset_t all,old;
  unsigned want=threads>1?min(threads,TEAM_MAX)-1:0;
  /* Fewer workers before no workers. The caller's own buffers and the later
   * growth of the serial path need room as well. */
  while (want && !lsx_dsd_memory_fits(want*TEAM_WORKER_CHARGE)) want/=2;
  if (!want) return NULL;
  t=lsx_dsd_calloc(1,sizeof(*t)+want*sizeof(*t->thread));
  if (!t) return NULL;
  t->charge=want*TEAM_WORKER_CHARGE;
  if (!lsx_dsd_memory_claim(t->charge)) {lsx_dsd_free(t);return NULL;}
  if (pthread_mutex_init(&t->lock,NULL)) goto no_lock;
  if (pthread_cond_init(&t->work,NULL)) goto no_work;
  if (pthread_cond_init(&t->idle,NULL)) goto no_idle;
  if (pthread_attr_init(&attr)) goto no_attr;
  if (pthread_attr_setstacksize(&attr,TEAM_STACK)) {
    pthread_attr_destroy(&attr);goto no_attr;
  }
  /* The process signal handlers belong to the coordinator. */
  sigfillset(&all);
  if (pthread_sigmask(SIG_SETMASK,&all,&old)) {
    pthread_attr_destroy(&attr);goto no_attr;
  }
  while (t->workers<want &&
      !pthread_create(&t->thread[t->workers],&attr,worker,t)) ++t->workers;
  pthread_sigmask(SIG_SETMASK,&old,NULL);
  pthread_attr_destroy(&attr);
  if (t->workers<want) {
    const uint64_t unused=(want-t->workers)*TEAM_WORKER_CHARGE;
    lsx_dsd_memory_release(unused);t->charge-=unused;
  }
  /* Every worker must run in the arithmetic environment that the caller
   * was admitted with. */
  pthread_mutex_lock(&t->lock);
  while (t->started<t->workers) pthread_cond_wait(&t->idle,&t->lock);
  pthread_mutex_unlock(&t->lock);
  if (!t->workers || t->unfit) {lsx_dsd_team_destroy(t);return NULL;}
  return t;
no_attr:
  pthread_cond_destroy(&t->idle);
no_idle:
  pthread_cond_destroy(&t->work);
no_work:
  pthread_mutex_destroy(&t->lock);
no_lock:
  lsx_dsd_memory_release(t->charge);lsx_dsd_free(t);
  return NULL;
}

unsigned lsx_dsd_team_size(const lsx_dsd_team *t) {return t?t->workers+1:1;}

static void submit(lsx_dsd_team *t,lsx_dsd_team_job *j,int first)
{
  lsx_dsd_team_job **at=&t->head;
  if (!j->tasks) return;
  pthread_mutex_lock(&t->lock);
  j->next=j->finished=0;
  if (!first) while (*at) at=&(*at)->link;
  j->link=*at;
  *at=j;
  if (j->tasks>1) pthread_cond_broadcast(&t->work);
  else pthread_cond_signal(&t->work);
  pthread_mutex_unlock(&t->lock);
}
void lsx_dsd_team_submit(lsx_dsd_team *t,lsx_dsd_team_job *j) {submit(t,j,0);}
void lsx_dsd_team_submit_first(lsx_dsd_team *t,lsx_dsd_team_job *j) {submit(t,j,1);}

void lsx_dsd_team_wait(lsx_dsd_team *t,lsx_dsd_team_job *j)
{
  pthread_mutex_lock(&t->lock);
  while (j->finished<j->tasks) {
    if (t->head) {
      unsigned i;
      lsx_dsd_team_job *mine=claim(t,&i);
      pthread_mutex_unlock(&t->lock);
      mine->task(mine->context,i);
      pthread_mutex_lock(&t->lock);
      if (++mine->finished==mine->tasks) pthread_cond_broadcast(&t->idle);
    } else pthread_cond_wait(&t->idle,&t->lock);
  }
  pthread_mutex_unlock(&t->lock);
}

void lsx_dsd_team_join(lsx_dsd_team *t,lsx_dsd_team_job *j)
{
  pthread_mutex_lock(&t->lock);
  while (j->next<j->tasks) {
    const unsigned i=j->next++;
    if (j->next==j->tasks) {
      lsx_dsd_team_job **at=&t->head;
      while (*at!=j) at=&(*at)->link;
      *at=j->link;
    }
    pthread_mutex_unlock(&t->lock);
    j->task(j->context,i);
    pthread_mutex_lock(&t->lock);
    if (++j->finished==j->tasks) pthread_cond_broadcast(&t->idle);
  }
  while (j->finished<j->tasks) pthread_cond_wait(&t->idle,&t->lock);
  pthread_mutex_unlock(&t->lock);
}

void lsx_dsd_team_destroy(lsx_dsd_team *t)
{
  unsigned i;
  if (!t) return;
  pthread_mutex_lock(&t->lock);
  t->stop=1;
  pthread_cond_broadcast(&t->work);
  pthread_mutex_unlock(&t->lock);
  for (i=0;i<t->workers;++i) pthread_join(t->thread[i],NULL);
  pthread_cond_destroy(&t->idle);pthread_cond_destroy(&t->work);
  pthread_mutex_destroy(&t->lock);
  lsx_dsd_memory_release(t->charge);
  lsx_dsd_free(t);
}
#else
lsx_dsd_team *lsx_dsd_team_create(unsigned threads) {(void)threads;return NULL;}
unsigned lsx_dsd_team_size(const lsx_dsd_team *t) {(void)t;return 1;}
void lsx_dsd_team_submit(lsx_dsd_team *t,lsx_dsd_team_job *j) {(void)t;(void)j;}
void lsx_dsd_team_submit_first(lsx_dsd_team *t,lsx_dsd_team_job *j) {(void)t;(void)j;}
void lsx_dsd_team_wait(lsx_dsd_team *t,lsx_dsd_team_job *j) {(void)t;(void)j;}
void lsx_dsd_team_join(lsx_dsd_team *t,lsx_dsd_team_job *j) {(void)t;(void)j;}
void lsx_dsd_team_destroy(lsx_dsd_team *t) {(void)t;}
#endif
