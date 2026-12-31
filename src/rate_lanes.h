/* Overlap-save blocks of one interpolator stage, several at a time
 * (rate_lanes/). Private to rate.c. */
#ifndef LSX_RATE_LANES_H
#define LSX_RATE_LANES_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
  size_t window,length,hop,kept; /* transform sizes; words between blocks */
  const double *coefs;           /* the stage's transformed filter */
  const double *w;               /* fft4g.c tables: nw words of w, nc of c */
  unsigned nw,nc;
  double gain;                   /* on every output word */
  const double *in;              /* 3 * hop + window words */
  double *out;                   /* 4 * kept words */
  double *work;                  /* lsx_rate_lanes_work() words */
} lsx_rate_lanes_job;
#define LSX_RATE_LANES 4u        /* blocks per call */
static inline size_t lsx_rate_lanes_work(size_t window,size_t length)
{return LSX_RATE_LANES*(2*window+length)+4;}
/* top: the largest magnitude of each block; infinite if a word is a NaN. */
void lsx_rate_lanes_avx2(const lsx_rate_lanes_job *,double *top);
/* Whole groups of n successive blocks; w, nw and nc are filled in. Returns
 * the blocks done (effects_i_dsp.c). */
size_t lsx_safe_rate_lanes(lsx_rate_lanes_job *,size_t n,double *top);
#endif
