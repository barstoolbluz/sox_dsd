/* Private, bounded native-rate SDM-7 stream. No borrowed buffers. */
#ifndef LSX_DSD_SDM7_H
#define LSX_DSD_SDM7_H
#include "sdm7/common/sdm7.h"
#define LSX_SDM7_CONTROLLER_ID "dfb69521a1daeef3cb05c99c8816b8ed7b2a113679be8cf1c3a5c763069fb09e"
#define LSX_SDM7_BLOCK 32768u
#define LSX_SDM7_LOOKAHEAD 64u
/* Imported kernel statuses: -1 invalid environment/input, 1 numerical
 * failure, 2 search exhaustion. Additional adapter failures are negative. */
enum { LSX_SDM7_ARGUMENT=-3, LSX_SDM7_RESOURCE=-4, LSX_SDM7_ENV=-5 };
typedef struct lsx_sdm7_stream lsx_sdm7_stream;
int lsx_sdm7_stream_create(unsigned workers,unsigned channel,unsigned channels,
    lsx_sdm7_stream **out);
void lsx_sdm7_stream_destroy(lsx_sdm7_stream *);
/* Transfer a quiescent pool between consecutive serial lanes. No stream
 * state, worker request or numerical/report state is transferred. */
void lsx_sdm7_stream_handoff(lsx_sdm7_stream *next,lsx_sdm7_stream *previous);
/* Transaction scratch for a permanently workerless stream. Preserve the
 * original requested count. Save is nonmutating; restore is allocation-free. */
size_t lsx_sdm7_stream_checkpoint_bytes(void);
int lsx_sdm7_stream_checkpoint_safe(const lsx_sdm7_stream *);
int lsx_sdm7_stream_save(const lsx_sdm7_stream *, lsx_sdm7_stream **);
void lsx_sdm7_stream_restore(lsx_sdm7_stream *, const lsx_sdm7_stream *);
size_t lsx_sdm7_stream_pending(const lsx_sdm7_stream *);
size_t lsx_sdm7_stream_space(const lsx_sdm7_stream *);
int lsx_sdm7_stream_push(lsx_sdm7_stream *,const double *,size_t *);
int lsx_sdm7_stream_end(lsx_sdm7_stream *);
int lsx_sdm7_stream_read(lsx_sdm7_stream *,int8_t *,size_t *);
int lsx_sdm7_stream_done(const lsx_sdm7_stream *);
const char *lsx_sdm7_stream_backend(const lsx_sdm7_stream *);
void lsx_sdm7_stream_state(const lsx_sdm7_stream *,sdm7_state *,sdm7_stats *);
void lsx_sdm7_stream_workers(const lsx_sdm7_stream *,unsigned *,unsigned *,uint64_t *);
static inline const char *lsx_sdm7_status_reason(int rc)
{
    switch (rc) {case 0:return "ok";case -1:return "invalid kernel input or environment";
    case 1:return "numerical failure";case 2:return "search exhaustion";
    case LSX_SDM7_ARGUMENT:return "invalid stream argument or backend";
    case LSX_SDM7_RESOURCE:return "worker or memory allocation failed";
    case LSX_SDM7_ENV:return "floating-point or affinity environment";
    default:return "unknown kernel failure";}
}
#endif
