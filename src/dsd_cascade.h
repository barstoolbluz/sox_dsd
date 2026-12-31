/* The factor-two FIR cascade of dsd_decode.c over long spans of decisions.
 * A span is cut into eight equal segments that are filtered side by side,
 * one per vector lane, stage after stage, so every load is aligned and every
 * vector is full. Each output is computed with the operations of the
 * one-window kernels in their order: the words are the same. */
#ifndef LSX_DSD_CASCADE_H
#define LSX_DSD_CASCADE_H
#include <stddef.h>
#include <stdint.h>

#define LSX_DSD_CASCADE_STAGES 8
#define LSX_DSD_CASCADE_SPAN 16384u /* decisions per call at most */

typedef struct {
  unsigned stages, sums;     /* sums: partial sums of the last bank's kernel */
  int tier;                  /* 0 not available, 2 AVX2, 3 AVX-512 */
  double (*single)(const double *,size_t,const double *,int); /* that kernel */
  struct {
    const double *h;
    unsigned taps;
    unsigned first;          /* index (0, 1) of the first input that completes an output */
  } stage[LSX_DSD_CASCADE_STAGES]; /* all but the last are 57-tap half-bands */
} lsx_dsd_cascade_plan;

/* The best tier of this host, or 0. SOX_DSD_CASCADE=0|avx2|avx512 limits it
 * (test control). half: the half-band bank of the caller. */
int lsx_dsd_cascade_select(const double *half);
/* Spans must be positive multiples of this and at most the maximum. */
size_t lsx_dsd_cascade_unit(const lsx_dsd_cascade_plan *);
/* Doubles of 64-byte aligned scratch for one call. */
size_t lsx_dsd_cascade_work(const lsx_dsd_cascade_plan *);
/* n decisions from words[0] (bit 0 first; 1 is +1), after those of words[-1].
 * hist[j], 0 < j < stages: the last taps - 1 inputs of stage j, oldest
 * first; updated. Writes n >> stages outputs. */
void lsx_dsd_cascade_run(const lsx_dsd_cascade_plan *,double *const *hist,
    const uint64_t *words,size_t n,double *out,double *work);

/* Rows are eight doubles, one per segment. Kernels, by tier; m % 4 is 0.
 * bits: out row k from the decision bytes at d + 2k .. d + 2k + 56.
 * half: out row k from the rows at in + 2k .. in + 2k + 56.
 * last: the same with a taps-long window and the order of sums.
 * line: as last, with consecutive outputs: k from in[2k .. 2k + taps - 1],
 *   even and odd inputs being at e and o. m is any; returns those done.
 * turn: byte 8i + k of d gets bit k of byte i of eight streams, step apart.
 * carry: a row of history is hist[r] and the first seven words of end's row r.
 * unroll: consecutive samples, m per segment, from rows; m % 4 is 0. */
typedef struct {
  void (*bits)(const double *h,const uint8_t *d,size_t m,double *out,double *rows);
  void (*half)(const double *h,const double *in,size_t m,double *out);
  void (*last)(const double *h,unsigned taps,unsigned sums,const double *in,size_t m,double *out);
  void (*turn)(const uint8_t *from,size_t step,size_t bytes,uint8_t *d);
  void (*carry)(const double *hist,const double *end,size_t rows,double *to);
  void (*unroll)(const double *rows,size_t m,double *out);
  size_t (*line)(const double *h,unsigned taps,unsigned sums,const double *e,const double *o,
      size_t m,double *out);
} lsx_dsd_cascade_kernels;
#define LSX_DSD_CASCADE_ROWS 256u /* rows of decisions expanded at a time */
extern const lsx_dsd_cascade_kernels lsx_dsd_cascade_avx2,lsx_dsd_cascade_avx512;
#endif
