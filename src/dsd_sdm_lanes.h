/* Fast two-channel paths of the one-bit modulators (sdm_lanes/). They give
 * the decisions and states of the reference kernels bit for bit; a block
 * that leaves the ordinary bounds is repeated by the reference kernel. */
#ifndef LSX_DSD_SDM_LANES_H
#define LSX_DSD_SDM_LANES_H
#include <stddef.h>
#include <stdint.h>

#define LSX_SDM_LANES_BLOCK 512u /* largest n of one call */

/* z: states, z[2*j+c] for coordinate j of channel c. x and y: the finite,
 * admitted inputs of channels 0 and 1. w[2*k+c]: decisions 64*k and up of
 * channel c, the first in the most significant bit, 1 for +1; unused low
 * bits are 0. Returns 0 if a bound was exceeded: drop z, peak and w. For one
 * channel, give both halves the same values. */
typedef int (*lsx_sdm_lanes_fn)(double *z, double *peak, const double *x,
    const double *y, size_t n, uint64_t *w);
/* One channel with a longer look-ahead: z[j] and, in every second word, w.
 * Faster than its share of a pair, slower than a pair for two channels. */
typedef int (*lsx_sdm_mono_fn)(double *z, double *peak, const double *x, size_t n, uint64_t *w);
typedef struct {
  lsx_sdm_lanes_fn dsd64, dsd128, dsd256, dsd1024;
  lsx_sdm_mono_fn dsd64_mono, dsd128_mono, dsd1024_mono; /* or NULL */
} lsx_sdm_lanes;
/* The best table for this processor, or NULL. SOX_DSD_SDM_LANES is a test
 * control: 0 (reference kernels only), avx2 or avx512; output is the same. */
const lsx_sdm_lanes *lsx_sdm_lanes_select(void);

#define LSX_SDM_LANES_DECLARE(t) \
  int lsx_sdm_lanes_##t##_dsd64(double *, double *, const double *, const double *, size_t, uint64_t *); \
  int lsx_sdm_lanes_##t##_dsd128(double *, double *, const double *, const double *, size_t, uint64_t *); \
  int lsx_sdm_lanes_##t##_dsd256(double *, double *, const double *, const double *, size_t, uint64_t *); \
  int lsx_sdm_lanes_##t##_dsd1024(double *, double *, const double *, const double *, size_t, uint64_t *);
LSX_SDM_LANES_DECLARE(avx2)
LSX_SDM_LANES_DECLARE(avx512)
int lsx_sdm_lanes_avx512_dsd64_mono(double *, double *, const double *, size_t, uint64_t *);
int lsx_sdm_lanes_avx512_dsd128_mono(double *, double *, const double *, size_t, uint64_t *);
int lsx_sdm_lanes_avx512_dsd1024_mono(double *, double *, const double *, size_t, uint64_t *);

/* Smallest and largest number of ones in the 28 decisions that end at each
 * of n new decisions. before: the previous decisions, the latest in bit 0
 * (28 are used). w has the layout above, stride 2. */
void lsx_sdm_lanes_population(uint32_t before, const uint64_t *w, size_t n,
    unsigned *least, unsigned *most);
/* The same for whole words, n / 64 of them; *count is the number of ones in
 * the window, updated, and *past the last word. Needs AVX-512BW. */
void lsx_sdm_lanes_avx512_population(uint64_t *past, const uint64_t *w, size_t words,
    unsigned *count, unsigned *least, unsigned *most);
/* The last 28 of before followed by n new decisions, the latest in bit 0. */
static inline uint32_t lsx_sdm_lanes_history(uint32_t before, const uint64_t *w, size_t n)
{
  const size_t k=n/64;
  const unsigned r=(unsigned)(n%64);
  const uint64_t past=k?w[2*k-2]:before;
  return (uint32_t)(r?past<<r|w[2*k]>>(64-r):past)&0xfffffffu;
}
#endif
