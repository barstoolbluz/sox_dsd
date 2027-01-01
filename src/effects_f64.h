/* Binary64 forms of the effects that --precision 64 runs (OI-PREC-01).
 *
 * An effect keeps its option parser, its start function and its state; only
 * the samples are wider. They are in the unit of sox_sample_t: full scale is
 * 2^31, so that the arithmetic is the one of the integer form, without its
 * rounding and its clipping. Private; no part of the effects ABI. */
#ifndef LSX_EFFECTS_F64_H
#define LSX_EFFECTS_F64_H
#include "sox_i.h"
#include "dsd_f64.h"

typedef int (*lsx_f64_flow_fn)(sox_effect_t *, const double *ibuf, double *obuf,
    size_t *isamp, size_t *osamp);
typedef int (*lsx_f64_drain_fn)(sox_effect_t *, double *obuf, size_t *osamp);

int lsx_biquad_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_dither_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_fade_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_fade_drain_f64(sox_effect_t *, double *, size_t *);
int lsx_gain_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_pad_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_pad_drain_f64(sox_effect_t *, double *, size_t *);
int lsx_remix_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_trim_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
int lsx_trim_drain_f64(sox_effect_t *, double *, size_t *);
int lsx_vol_flow_f64(sox_effect_t *, const double *, double *, size_t *, size_t *);
/* rate: with reference words (the zero-spill lane) or, with iref and oref
 * NULL, without. Call lsx_rate_enable_f64 before the effect starts. */
void lsx_rate_enable_f64(sox_effect_t *);
int lsx_rate_flow_f64(sox_effect_t *, const double *iref, const double *ibuf,
    double *oref, double *obuf, size_t *isamp, size_t *osamp);
int lsx_rate_drain_f64(sox_effect_t *, double *oref, double *obuf, size_t *osamp);
size_t lsx_rate_f64_history(const sox_effect_t *); /* bytes, all flows */

/* A chain of them. While it is open on a sox_effects_chain_t, sox_add_effect
 * puts every effect into it, so that the caller orders and inserts effects as
 * for the integer chain. Frames are interleaved and normalized to +-1. In a
 * paired chain a frame is N continued words, then N reference words, and the
 * effects keep the zero-spill contract (docs/dsd/ZERO_SPILL.md). */
typedef struct lsx_f64_chain lsx_f64_chain;
typedef enum {
  LSX_F64_CHAIN_FAILED = -1, LSX_F64_CHAIN_NEED_INPUT, LSX_F64_CHAIN_OUTPUT,
  LSX_F64_CHAIN_DONE
} lsx_f64_chain_status;

/* Whether an effect has a binary64 form (by name; a fixed gain is a matter of
 * its options), and whether it needs the reference words of a decode. */
int lsx_f64_effect_supported(const char *name);
int lsx_f64_effect_pairs(const char *name);
/* The clocks of the decoder before the chain and the encoder behind it, or 0. */
lsx_f64_chain *lsx_f64_chain_create(int paired, double decoded_hz, double encoded_hz);
void lsx_f64_chain_open(lsx_f64_chain *, sox_effects_chain_t *);
void lsx_f64_chain_close(void);
int lsx_f64_chain_wrap(sox_effects_chain_t *, sox_effect_t *, sox_signalinfo_t *,
    sox_signalinfo_t const *, int *result);
/* After the last effect: allocate the buffers. max_in frames per push. */
int lsx_f64_chain_start(lsx_f64_chain *, size_t *max_in);
int lsx_f64_chain_ends_with_rate(const lsx_f64_chain *);
/* The PCM signal behind the last effect; length as SoX computes it. */
const sox_signalinfo_t *lsx_f64_chain_signal(const lsx_f64_chain *);
/* Scale up to max_in frames into the chain, only after NEED_INPUT. */
int lsx_f64_chain_push(lsx_f64_chain *, const double *cont, const double *ref, size_t frames);
void lsx_f64_chain_eof(lsx_f64_chain *);
/* The next output frames, valid until the next call. */
lsx_f64_chain_status lsx_f64_chain_pull(lsx_f64_chain *, const double **frames, size_t *n);
void lsx_f64_chain_destroy(lsx_f64_chain *);
#endif
