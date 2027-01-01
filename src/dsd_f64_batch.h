/* Batch engine of the native binary64 encoder (dsd_f64.c): the serial path
 * and the worker-team path for channels without edge words. Decisions and
 * reports are those of the frame-by-frame encoder. */
#ifndef LSX_DSD_F64_BATCH_H
#define LSX_DSD_F64_BATCH_H
#include "dsd_f64.h"
struct lsx_dsd_team;
typedef struct lsx_dsd_f64_batch lsx_dsd_f64_batch;
/* Take over the pristine channels. team NULL: everything runs in the caller.
 * NULL if a channel or the memory budget does not allow it; then nothing has
 * changed. */
lsx_dsd_f64_batch *lsx_dsd_f64_batch_create(lsx_pcmdsd *const *,unsigned channels,
    uint32_t source_hz,uint32_t native_hz,struct lsx_dsd_team *team);
/* Room for more frames; copy them with admit (0: a word is not finite). */
size_t lsx_dsd_f64_batch_space(const lsx_dsd_f64_batch *);
int lsx_dsd_f64_batch_admit(lsx_dsd_f64_batch *,const double *interleaved,size_t frames);
/* Finished decisions that wait for the caller. */
size_t lsx_dsd_f64_batch_waiting(const lsx_dsd_f64_batch *);
size_t lsx_dsd_f64_batch_capacity(const lsx_dsd_f64_batch *);
/* Up to n of them, as a packed block or as words. */
size_t lsx_dsd_f64_batch_drain(lsx_dsd_f64_batch *,sox_sample_t *,sox_dsd_packed_block_t *,size_t n);
/* Advance by one round once nothing waits and the staging batch is full, or
 * the input has ended (eof). done: all decisions have been handed out.
 * A failure comes after the decisions of the frames before it. */
sox_dsd_status_t lsx_dsd_f64_batch_advance(lsx_dsd_f64_batch *,int eof);
int lsx_dsd_f64_batch_done(const lsx_dsd_f64_batch *);
/* No more input will come, but the stream does not end: advance(b,0) takes
 * what it has until nothing waits. 0: nothing is left. */
int lsx_dsd_f64_batch_flush(lsx_dsd_f64_batch *);
/* Source frames before a failure. */
uint64_t lsx_dsd_f64_batch_failed_at(const lsx_dsd_f64_batch *);
/* Stop the team's use of the channels. 1 if a round was dropped. */
int lsx_dsd_f64_batch_quiesce(lsx_dsd_f64_batch *);
void lsx_dsd_f64_batch_destroy(lsx_dsd_f64_batch *);
#endif
