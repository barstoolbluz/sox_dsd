/* Private Phase 05B binary64 decoder boundary, not part of the public ABI.
 * The qualified public decoder owns all FIR/SRC/delay/tail arithmetic. */
#ifndef LSX_DSD_F64_DECODE_H
#define LSX_DSD_F64_DECODE_H
#include "sox_dsd.h"
#include <stdint.h>

typedef struct {
  sox_dsd_decoder_t *api;
  uint64_t native_seen, pcm_seen;
  uint64_t native_expected, pcm_expected;
  sox_dsd_status_t error;
  int length_known, finishing, finished, paired;
  int borrowed;                          /* the lanes belong to the caller */
  sox_dsd_decode_options_t options;
  uint64_t charge;                       /* ledger bytes of api */
  struct lsx_dsd_f64_decode_team *team;  /* NULL: serial */
} lsx_dsd_f64_decode;

sox_dsd_status_t lsx_dsd_f64_decode_init(lsx_dsd_f64_decode *d,
    const sox_dsd_decode_options_t *options, int length_known,
    uint64_t native_frames);
/* The input/output counts are in interleaved *frames*, not sample words.
 * Successful output stays binary64; no signed-32 conversion exists here. */
sox_dsd_status_t lsx_dsd_f64_decode_process(lsx_dsd_f64_decode *d,
    const sox_sample_t *in, size_t *native_frames, double *pcm,
    size_t *pcm_frames);
sox_dsd_status_t lsx_dsd_f64_decode_process_packed(lsx_dsd_f64_decode *d,
    const sox_dsd_packed_block_t *in, size_t start,
    size_t *native_frames, double *pcm, size_t *pcm_frames);
sox_dsd_status_t lsx_dsd_f64_decode_finish(lsx_dsd_f64_decode *d,
    double *pcm, size_t *pcm_frames);
/* Optional worker team (dsd_team.h), given before the first native frame. PCM
 * words are those of the serial decoder; only their delay differs. */
struct lsx_dsd_team;
int lsx_dsd_f64_decode_threads(lsx_dsd_f64_decode *,struct lsx_dsd_team *);
/* The same over the caller's pristine single-channel decoders, one per channel
 * and created from these options with channels 1: they give the same words as
 * by themselves. The caller keeps them and destroys them after d. Returns 1 if
 * d works; 0 leaves the decoders as they were. */
int lsx_dsd_f64_decode_lanes(lsx_dsd_f64_decode *d,const sox_dsd_decode_options_t *,
    int paired,sox_dsd_decoder_t *const *lanes,struct lsx_dsd_team *team);
void lsx_dsd_f64_decode_quiesce(lsx_dsd_f64_decode *);
/* A native source that failed: the PCM of the frames that came, without an
 * end of the stream; 0 frames: no more. */
sox_dsd_status_t lsx_dsd_f64_decode_flush_ref(lsx_dsd_f64_decode *d,
    double *pcm,double *ref,size_t *pcm_frames);
/* A job that failed downstream reports the decoder at its PCM frame `pcm',
 * not at the frame that buffering reached. Returns the native frames of it. */
uint64_t lsx_dsd_f64_decode_report_at(lsx_dsd_f64_decode *d,uint64_t pcm);
void lsx_dsd_f64_decode_destroy(lsx_dsd_f64_decode *d);
/* Zero-spill pairing: a paired decoder; *_ref also deliver its reference words. */
sox_dsd_status_t lsx_dsd_f64_decode_init_paired(lsx_dsd_f64_decode *d,
    const sox_dsd_decode_options_t *o,int known,uint64_t frames);
sox_dsd_status_t lsx_dsd_f64_decode_process_ref(lsx_dsd_f64_decode *d,
    const sox_sample_t *in,size_t *nf,double *pcm,double *ref,size_t *pf);
sox_dsd_status_t lsx_dsd_f64_decode_process_packed_ref(lsx_dsd_f64_decode *d,
    const sox_dsd_packed_block_t *in,size_t start,
    size_t *nf,double *pcm,double *ref,size_t *pf);
sox_dsd_status_t lsx_dsd_f64_decode_finish_ref(lsx_dsd_f64_decode *d,
    double *pcm,double *ref,size_t *pf);
#endif
