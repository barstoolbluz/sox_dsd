/* AVX-512F forms of the edge prediction's loops (dsd_edge.c), word for word
 * equal to its scalar code, and their division among threads. */
#ifndef LSX_DSD_EDGE_LANES_H
#define LSX_DSD_EDGE_LANES_H
#include <stddef.h>

/* autocorr() for the lags from .. m; from is a multiple of 16. */
void lsx_dsd_edge_lanes_autocorr(const double *y,size_t n,unsigned from,unsigned m,
    double *aut,double *autl);

/* One step of levinson(): c[j] += r c[i-1-j] for j < i, c[i] = r, and the
 * whole groups of lev_dot() for step i + 1 of the new c: q = p[l] + p[l+4].
 * Returns the number of terms summed. The exact error of a product comes
 * from a fused multiply-subtract; Dekker's splitting gives the same value. */
unsigned lsx_dsd_edge_lanes_step(double *ch,double *cl,const double *ah,const double *al,
    unsigned i,double rh,double rl,double *qh,double *ql);

/* extrapolate() by blocks: the products with samples from before a block are
 * summed for all its values at once, by any number of threads; one thread
 * adds the rest value by value. Only the owner's calls return a result. */
#define LSX_DSD_EDGE_CHUNKS 8u
#define LSX_DSD_EDGE_CHUNK 12u
typedef struct {
  const double *r;unsigned m;
  const double *base;                  /* first window of the block */
  double *state;                       /* CHUNKS * CHUNK * 16 doubles, 64-byte aligned */
  unsigned long ticket;                /* block << 8 | next chunk; atomic */
  unsigned done;                       /* chunks of the block; atomic */
  int over;                            /* atomic */
} lsx_dsd_edge_share;
void lsx_dsd_edge_lanes_help(lsx_dsd_edge_share *);
size_t lsx_dsd_edge_lanes_extrapolate(lsx_dsd_edge_share *,double *y,double *out,
    size_t nout,double bound,double *energy);
#endif
