/* Private worker team for the native binary64 encode, decode and transcode
 * runners. POSIX threads, no OpenMP region, no CPU affinity and no topology
 * assumption. The coordinator submits jobs of independent tasks and helps to
 * run them while it waits, so a team of N threads is N - 1 workers and the
 * coordinator. Which thread runs a task never changes a result: a task owns
 * all of its mutable state until its job is done. */
#ifndef LSX_DSD_TEAM_H
#define LSX_DSD_TEAM_H
typedef struct lsx_dsd_team lsx_dsd_team;
typedef void (*lsx_dsd_team_task)(void *context, unsigned index);
typedef struct lsx_dsd_team_job {
  lsx_dsd_team_task task;
  void *context;
  unsigned tasks;              /* set by the submitter */
  unsigned next, finished;     /* owned by the team */
  struct lsx_dsd_team_job *link;
} lsx_dsd_team_job;

/* Threads that --multi-threaded, OMP_NUM_THREADS and the permitted CPUs
 * allow. 1 without --multi-threaded or without OpenMP support. */
unsigned lsx_dsd_team_threads(void);
/* At most `threads` threads including the caller. Every worker is charged to
 * the memory ledger before it starts. A tight budget or a failed thread
 * start gives a smaller team; NULL means serial operation. Never refuses. */
lsx_dsd_team *lsx_dsd_team_create(unsigned threads);
unsigned lsx_dsd_team_size(const lsx_dsd_team *);
/* A task may submit further jobs. submit_first goes ahead of waiting jobs. */
void lsx_dsd_team_submit(lsx_dsd_team *, lsx_dsd_team_job *);
void lsx_dsd_team_submit_first(lsx_dsd_team *, lsx_dsd_team_job *);
void lsx_dsd_team_wait(lsx_dsd_team *, lsx_dsd_team_job *);
/* Wait for a job by running only its own tasks: for a task that has divided
 * its work and must not take up another. */
void lsx_dsd_team_join(lsx_dsd_team *, lsx_dsd_team_job *);
void lsx_dsd_team_destroy(lsx_dsd_team *);
#endif
