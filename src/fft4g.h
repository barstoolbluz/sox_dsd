/* Copyright (c) 2008 Rob Sykes (robs@users.sourceforge.net)
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or (at
 * your option) any later version.
 *
 * This library is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this library; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef LSX_FFT4G_H
#define LSX_FFT4G_H

#define FFT4G_MAX_SIZE (1U << 31)

void lsx_cdft(size_t, int, double *, unsigned *, double *);
void lsx_rdft(size_t, int, double *, unsigned *, double *);
/* Private ordered finite-SRC research leaf. Tier 0 is scalar. */
void lsx_rdft_ordered(size_t, int, double *, unsigned *, double *, unsigned tier);
void lsx_ddct(size_t, int, double *, unsigned *, double *);
void lsx_ddst(size_t, int, double *, unsigned *, double *);
void lsx_dfct(size_t, double *, double *, unsigned *, double *);
void lsx_dfst(size_t, double *, double *, unsigned *, double *);

void lsx_cdft_f(size_t, int, float *, unsigned *, float *);
void lsx_rdft_f(size_t, int, float *, unsigned *, float *);
void lsx_ddct_f(size_t, int, float *, unsigned *, float *);
void lsx_ddst_f(size_t, int, float *, unsigned *, float *);
void lsx_dfct_f(size_t, float *, float *, unsigned *, float *);
void lsx_dfst_f(size_t, float *, float *, unsigned *, float *);

/* floor(log2(floor(l/2)+.5)/2) for integer l >= 2.
 * Group binary digits in pairs; avoid a reaching libm decision.  For
 * l=0,1 retain the historic three-entry result (truncation toward zero). */
static inline size_t dft_br_len(size_t l)
{
  size_t n = 1;
  for (l /= 2; l >= 4; l /= 4)
    n *= 2;
  return 2 + n;
}
#define dft_sc_len(l) ((size_t)l / 2)

/* Over-allocate h by 2 to use these macros */
#define LSX_PACK(h, n)   h[1] = h[n]
#define LSX_UNPACK(h, n) h[n] = h[1], h[n + 1] = h[1] = 0;

#endif /* LSX_FFT4G_H */
