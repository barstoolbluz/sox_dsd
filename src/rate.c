/* Effect: change sample rate  Copyright (c) 2008,12 robs@users.sourceforge.net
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

/* Inspired by, and builds upon some of the ideas presented in:
 * `The Quest For The Perfect Resampler' by Laurent De Soras;
 * http://ldesoras.free.fr/doc/articles/resampler-en.pdf */

#ifdef NDEBUG /* Enable assert always. */
#undef NDEBUG /* Must undef above assert.h or other that might include it. */
#endif

#define _GNU_SOURCE

/* The automatic PCM -> DSF route resamples before invoking the legacy SDM
 * through dither. FMA contraction in the resampler changes some integer PCM
 * samples by an LSB even when the same WAV is supplied, and therefore changes
 * the subsequent 1-bit stream. Preserve the default build's rounding here. */
#if defined(__clang__)
# pragma clang fp contract(off)
#elif defined(__GNUC__)
# pragma GCC optimize ("fp-contract=off")
#endif

#include "sox_i.h"
#include <inttypes.h>
#include "dsd_compat_math/legacy-trig.h"
#include "dsd_kernels.h"
#include "fft4g.h"
#include "dft_filter.h"
#include "rate_internal.h"
#include "dsd.h"
#include "r7_spectral.h"
#include "dsd_edge.h"

typedef double raw_coef_t;

#if 0 /* For float32 version, as used in foobar */
  #define sample_t   float
  #define num_coefs4 ((num_coefs + 3) & ~3) /* align coefs for SSE */
  #define coefs4_check(i) ((i) < num_coefs)
#else
  #define sample_t   double
  #define num_coefs4 num_coefs
  #define coefs4_check(i) 1
#endif

#if defined M_PIl
  #define hi_prec_clock_t long double /* __float128 is also a (slow) option */
#else
  #define hi_prec_clock_t double
#endif

#define coef(coef_p, interp_order, fir_len, phase_num, coef_interp_num, fir_coef_num) coef_p[(fir_len) * ((interp_order) + 1) * (phase_num) + ((interp_order) + 1) * (fir_coef_num) + (interp_order - coef_interp_num)]

static sample_t * prepare_coefs(raw_coef_t const * coefs, int num_coefs,
    int num_phases, int interp_order, int multiplier, int checked)
{
  int i, j, length = num_coefs4 * num_phases;
  sample_t * result;
  double fm1 = coefs[0], f1 = 0, f2 = 0;

  if (checked) {
    if (length<=0 || (size_t)length>SIZE_MAX/sizeof(*result)/(interp_order+1)) return NULL;
    result=lsx_dsd_malloc((size_t)length*(interp_order+1)*sizeof(*result));
    if (!result) return NULL;
  } else lsx_valloc(result, length * (interp_order + 1));

  for (i = num_coefs4 - 1; i >= 0; --i)
    for (j = num_phases - 1; j >= 0; --j) {
      double f0 = fm1, b = 0, c = 0, d = 0; /* = 0 to kill compiler warning */
      int pos = i * num_phases + j - 1;
      fm1 = coefs4_check(i) && pos > 0 ? coefs[pos - 1] * multiplier : 0;
      switch (interp_order) {
        case 1: b = f1 - f0; break;
        case 2: b = f1 - (.5 * (f2+f0) - f1) - f0; c = .5 * (f2+f0) - f1; break;
        case 3: c=.5*(f1+fm1)-f0;d=(1/6.)*(f2-f1+fm1-f0-4*c);b=f1-f0-d-c; break;
        default: if (interp_order) assert(0);
      }
      #define coef_coef(x) \
        coef(result, interp_order, num_coefs4, j, x, num_coefs4 - 1 - i)
      coef_coef(0) = f0;
      if (interp_order > 0) coef_coef(1) = b;
      if (interp_order > 1) coef_coef(2) = c;
      if (interp_order > 2) coef_coef(3) = d;
      #undef coef_coef
      f2 = f1, f1 = f0;
    }
  return result;
}

typedef struct { /* So generated filter coefs may be shared between channels */
  sample_t   * poly_fir_coefs;
  dft_filter_t dft_filter[2];
  unsigned paired; /* private finite SRC carrying lsx_rate_pair words */
} rate_shared_t;

struct stage;
struct rate_pair_work;
typedef void (* stage_fn_t)(struct stage * input, fifo_t * output);
typedef struct stage {
  /* Common to all stage types: */
  stage_fn_t fn;
  fifo_t     fifo;
  size_t     pre;       /* Number of past samples to store */
  size_t     pre_post;  /* pre + number of future samples to store */
  size_t     preload;   /* Number of zero samples to pre-load the fifo */
  double     out_in_ratio; /* For buffer management. */

  /* For a stage with variable (run-time generated) filter coefs: */
  rate_shared_t * shared;
  unsigned   checked, failed; /* finite stage allocation failure is terminal */
  unsigned   ordered_fft_tier; /* private finite SRC only; immutable */
  int        dft_filter_num; /* Which, if any, of the 2 DFT filters to use */
  size_t     edge_discard; /* initial DFT output padding, decoder only */
  /* Paired decoder SRC: leading outputs (after edge_discard) that lie
   * before the real origin. The pre-edge-fix SRC started every stage on a
   * zero history, so their reference words are +0; continued words keep
   * the stage's own outputs (the continuation and its filter ringing). */
  size_t     ref_zero;
  /* This stage's FIFO carries lsx_rate_pair words now. Set from
   * shared->paired at init; the rate effect may switch it per context
   * (rate_set_single / rate_set_paired) while both streams agree. */
  unsigned   paired;
  /* Paired SRC only: per-context scratch, empty between calls. */
  struct rate_pair_work *pair_work;

  /* For a stage with variable L/M: */
  union {               /* 32bit.32bit fixed point arithmetic */
    #if defined(WORDS_BIGENDIAN)
    struct {int32_t integer; uint32_t fraction;} parts;
    #else
    struct {uint32_t fraction; int32_t integer;} parts;
    #endif
    int64_t all;
    #define MULT32 (65536. * 65536.)

    hi_prec_clock_t hi_prec_clock;
  } at, step;
  sox_bool   use_hi_prec_clock;
  int        L, remL, remM;
  int        n, phase_bits;
  /* Exact rational interpolated clock, private paced encoder only.
   * Zero denominator selects the unchanged legacy clock. */
  uint64_t exact_num, exact_den, exact_phase;
} stage_t;

static uint64_t rate_gcd64(uint64_t a, uint64_t b)
{
  while (b) {uint64_t t=a%b; a=b; b=t;}
  return a;
}

/* Reduce cross factors before multiplying. Inputs are exact integer Hz and
 * the actual integer stage factors, never reconstructed from binary64 ratios. */
static int rate_exact_step(uint32_t in, uint32_t out, int shift,
    int preL, int preM, int postL, int postM, uint64_t *n, uint64_t *d)
{
  uint64_t a[3]={in,(uint64_t)preL,(uint64_t)postL};
  uint64_t b[4]={out,(uint64_t)max(preM,1),(uint64_t)postM,0};
  if (shift<0 || shift>=64 || preL<1 || preM<0 || postL<1 || postM<1) return 0;
  b[3]=UINT64_C(1)<<shift;
  for (unsigned i=0;i<3;++i) for (unsigned j=0;j<4;++j) {
    uint64_t g=rate_gcd64(a[i],b[j]);a[i]/=g;b[j]/=g;
  }
  *n=*d=1;
  for (unsigned i=0;i<3;++i) {if (*n>UINT64_MAX/a[i]) return 0;*n*=a[i];}
  for (unsigned j=0;j<4;++j) {if (*d>UINT64_MAX/b[j]) return 0;*d*=b[j];}
  return 1;
}

static int rate_exact_equal(uint64_t n,uint64_t d,uint64_t m,uint64_t l)
{
  uint64_t g=rate_gcd64(m,l);
  return n==m/g && d==l/g;
}

/* Advance normalized exact phase; no multiplication or addition can wrap. */
static void rate_exact_advance(uint64_t num,uint64_t den,
    size_t *pos,uint64_t *phase)
{
  uint64_t q=num/den,r=num%den;
  assert(q<=SIZE_MAX-*pos);
  *pos+=(size_t)q;
  if (*phase>=den-r) {assert(*pos<SIZE_MAX);++*pos;*phase-=den-r;}
  else *phase+=r;
}
static uint32_t rate_exact_fraction(uint64_t phase,uint64_t den)
{
  if (den<=UINT32_MAX) return (uint32_t)((phase<<32)/den);
  /* Exact binary long division, with no 128-bit arithmetic dependency. */
  uint32_t out=0;
  for (unsigned k=0;k<32;++k) {
    out<<=1;
    if (phase>=den-phase) {phase-=den-phase;out|=1;}
    else phase+=phase;
  }
  return out;
}
static size_t rate_exact_count(const stage_t *p,size_t n)
{
  uint64_t den=p->exact_den,num=p->exact_num,phase=p->exact_phase;
  if (!n) return 0;
  if (n<=UINT64_MAX/den) {
    uint64_t span=(uint64_t)n*den-phase;
    uint64_t q=span/num+(span%num!=0);
    assert(q<=SIZE_MAX);return (size_t)q;
  }
  /* Local bounded passes normally use the direct quotient; safe fallback
   * for unusually wide denominators. */
  size_t pos=0,count=0;
  while (pos<n) {assert(count<SIZE_MAX);++count;rate_exact_advance(num,den,&pos,&phase);}
  return count;
}


#if 0
#define stage_occupancy(s) max(0, lsx_fifo_occupancy(&(s)->fifo) - (s)->pre_post)
#else
#define stage_occupancy(s) \
    ((lsx_fifo_occupancy(&(s)->fifo) > (s)->pre_post) \
   ? (lsx_fifo_occupancy(&(s)->fifo) - (s)->pre_post) : 0)
#endif
#define stage_read_p(s) ((s)->fifo.data ? (sample_t *)((s)->fifo.data+(s)->fifo.begin)+(s)->pre : NULL)

static sample_t *stage_reserve(stage_t *s,fifo_t *f,size_t n)
{
  void *out;
  if (!s->checked) return lsx_fifo_reserve(f,n);
  if (!lsx_fifo_reserve_checked(f,n,&out)) {s->failed=1;return NULL;}
  return out;
}

static void cubic_stage_fn(stage_t * p, fifo_t * output_fifo)
{
  int i, num_in = stage_occupancy(p), max_num_out = 1 + num_in*p->out_in_ratio;
  sample_t const * input = stage_read_p(p);
  sample_t * output = stage_reserve(p,output_fifo,max_num_out);
  if (p->failed) return;

  for (i = 0; p->at.parts.integer < num_in; ++i, p->at.all += p->step.all) {
    sample_t const * s = input + p->at.parts.integer;
    sample_t x = p->at.parts.fraction * (1 / MULT32);
    sample_t b = .5*(s[1]+s[-1])-*s, a = (1/6.)*(s[2]-s[1]+s[-1]-*s-4*b);
    sample_t c = s[1]-*s-a-b;
    output[i] = ((a*x + b)*x + c)*x + *s;
  }
  assert(max_num_out - i >= 0);
  lsx_fifo_trim_by(output_fifo, max_num_out - i);
  lsx_fifo_read(&p->fifo, p->at.parts.integer, NULL);
  p->at.parts.integer = 0;
}

static void stage_rdft(stage_t const *p, unsigned len, int type, double *output)
{
  if (p->ordered_fft_tier) lsx_safe_rdft_ordered(len, type, output, p->ordered_fft_tier);
  else lsx_safe_rdft(len, type, output);
}

/* One overlap-save block on the stage-input window `input`, into the
 * dft_length words at `output`. rem is the block's div remainder. Returns
 * the kept output count; updates only remL/remM. */
static size_t dft_block(stage_t * p, sample_t const * input, sample_t * output, int rem)
{
  sample_t tmp;
  size_t i, kept;
  int j;
  rate_shared_t const * s = p->shared;
  dft_filter_t const * f = &s->dft_filter[p->dft_filter_num];
  int const overlap = f->num_taps - 1;

  if (lsx_is_power_of_2(p->L)) { /* F-domain */
    size_t portion = f->dft_length / p->L;
    memcpy(output, input, (unsigned)portion * sizeof(*output));
    stage_rdft(p, portion, 1, output);
    for (i = portion + 2; i < (portion << 1); i += 2)
      output[i] = output[(portion << 1) - i],
      output[i+1] = -output[(portion << 1) - i + 1];
    output[portion] = output[1];
    output[portion + 1] = 0;
    output[1] = output[0];
    for (portion <<= 1; i < f->dft_length; i += portion, portion <<= 1) {
      memcpy(output + i, output, portion * sizeof(*output));
      output[i + 1] = 0;
    }
  } else {
    if (p->L == 1)
      memcpy(output, input, f->dft_length * sizeof(*output));
    else {
      memset(output, 0, f->dft_length * sizeof(*output));
      for (j = 0, i = p->remL; i < f->dft_length; ++j, i += p->L)
        output[i] = input[j];
      p->remL = p->L - 1 - rem;
    }
    stage_rdft(p, f->dft_length, 1, output);
  }
  output[0] *= f->coefs[0];
  if (p->step.parts.integer > 0) {
    output[1] *= f->coefs[1];
#ifdef LSX_R7_SPECTRAL_X86
    if (p->ordered_fft_tier==4) r7_spectral_avx2(output,f->coefs,f->dft_length);
    else
#endif
    for (i = 2; i < f->dft_length; i += 2) {
      tmp = output[i];
      output[i  ] = f->coefs[i  ] * tmp - f->coefs[i+1] * output[i+1];
      output[i+1] = f->coefs[i+1] * tmp + f->coefs[i  ] * output[i+1];
    }
    stage_rdft(p, f->dft_length, -1, output);
    if (p->step.parts.integer != 1) {
      for (j = 0, i = p->remM; i < f->dft_length - overlap; ++j,
          i += p->step.parts.integer)
        output[j] = output[i];
      p->remM = i - (f->dft_length - overlap);
      kept = (size_t)j;
    }
    else kept = (size_t)(f->dft_length - overlap);
  }
  else { /* F-domain */
    int m = -p->step.parts.integer;
#ifdef LSX_R7_SPECTRAL_X86
    if (p->ordered_fft_tier==4) {
      i=max(2,f->dft_length >> m);
      r7_spectral_avx2(output,f->coefs,i);
    } else
#endif
    for (i = 2; i < (f->dft_length >> m); i += 2) {
      tmp = output[i];
      output[i  ] = f->coefs[i  ] * tmp - f->coefs[i+1] * output[i+1];
      output[i+1] = f->coefs[i+1] * tmp + f->coefs[i  ] * output[i+1];
    }
    output[1] = f->coefs[i] * output[i] - f->coefs[i+1] * output[i+1];
    stage_rdft(p, f->dft_length >> m, -1, output);
    kept = (size_t)f->dft_length -
        (size_t)((((1 << m) - 1) * f->dft_length + overlap) >> m);
  }
  return kept;
}

static void dft_stage_run(stage_t * p, fifo_t * output_fifo, size_t blocks)
{
  sample_t * output;
  size_t num_in = max(0, lsx_fifo_occupancy(&p->fifo));
  rate_shared_t const * s = p->shared;
  dft_filter_t const * f = &s->dft_filter[p->dft_filter_num];
  int const overlap = f->num_taps - 1;

  while (blocks && p->remL + p->L * num_in >= f->dft_length) {
    size_t kept;
    --blocks;
    div_t divd = div(f->dft_length - overlap - p->remL + p->L - 1, p->L);
    sample_t const * input = lsx_fifo_read_ptr(&p->fifo);
    output = stage_reserve(p,output_fifo,f->dft_length);
    if (p->failed) return;
    lsx_fifo_read(&p->fifo, divd.quot, NULL);
    num_in -= divd.quot;
    kept = dft_block(p, input, output, divd.rem);
    if (p->edge_discard) {
      const size_t drop = min(kept, p->edge_discard);
      memmove(output, output + drop, (kept - drop) * sizeof(*output));
      kept -= drop;
      p->edge_discard -= drop;
    }
    lsx_fifo_trim_by(output_fifo, (size_t)f->dft_length - kept);
  }
}

static void dft_stage_fn(stage_t *p,fifo_t *output_fifo)
{
  dft_stage_run(p,output_fifo,SIZE_MAX);
}

static int dft_stage_init(
    unsigned instance, double Fp, double Fs, double Fn, double att,
    double phase, stage_t * stage, int L, int M, int checked)
{
  dft_filter_t * f = &stage->shared->dft_filter[instance];

  if (!f->num_taps) {
    int num_taps = 0, dft_length, i;
    int k = phase == 50 && lsx_is_power_of_2(L) && Fn == L? L << 1 : 4;
    double * h = checked?lsx_design_lpf_checked(Fp,Fs,Fn,att,&num_taps,-k,-1.):
        lsx_design_lpf(Fp, Fs, Fn, att, &num_taps, -k, -1.);
    if (!h) return SOX_ENOMEM;

    if (phase != 50)
      lsx_fir_to_phase(&h, &num_taps, &f->post_peak, phase);
    else f->post_peak = num_taps / 2;

    dft_length = lsx_set_dft_length(num_taps);

    if (L > dft_length) {
      lsx_fail("invalid DFT parameters");
      if (checked) lsx_dsd_free(h); else free(h);
      return SOX_EINVAL;
    }

    if (checked) {
      if (dft_length<=0 || (size_t)dft_length>SIZE_MAX/sizeof(*f->coefs)) {
        if (checked) lsx_dsd_free(h); else free(h);return SOX_ENOMEM;
      }
      f->coefs=lsx_dsd_calloc((size_t)dft_length,sizeof(*f->coefs));
      if (!f->coefs) {if (checked) lsx_dsd_free(h); else free(h);return SOX_ENOMEM;}
    } else lsx_vcalloc(f->coefs, dft_length);
    for (i = 0; i < num_taps; ++i)
      f->coefs[(i + dft_length - num_taps + 1) & (dft_length - 1)]
        = h[i] / dft_length * 2 * L;
    if (checked) lsx_dsd_free(h); else free(h);
    f->num_taps = num_taps;
    f->dft_length = dft_length;
    if (checked) {
      if (!lsx_safe_rdft_checked(dft_length,1,f->coefs)) return SOX_ENOMEM;
    } else lsx_safe_rdft(dft_length, 1, f->coefs);
    lsx_debug("fir_len=%i dft_length=%i Fp=%g Fs=%g Fn=%g att=%g %i/%i",
        num_taps, dft_length, Fp, Fs, Fn, att, L, M);
  }
  stage->fn = dft_stage_fn;
  stage->preload = f->post_peak / L;
  stage->remL    = f->post_peak % L;
  stage->L = L;
  stage->step.parts.integer = abs(3-M) == 1 && Fs == 1? -M/2 : M;
  stage->dft_filter_num = instance;

  return SOX_SUCCESS;
}

/* Paired private SRC (OI-W2-02). Every stage FIFO carries lsx_rate_pair
 * words. The reference stream runs through the unchanged stage arithmetic,
 * so it equals the unpaired SRC bit for bit. A continued word may differ
 * only where that output's literal support contains a continued input
 * word that differs (bitwise) from its reference word; every other
 * continued word is a copy of the reference word, never a recomputation
 * or a zero correction. FFT stages run a second block transform only for a
 * block whose input window has such a word. Direct-form stages (half-band,
 * polyphase, cubic) run both streams: identical support gives identical
 * words by construction. */
typedef struct rate_pair_work {
  size_t cap;          /* words in each in[] buffer */
  double *in[2];       /* stage input: reference, continued */
  double *blk[2];      /* FFT stage block outputs, dft_length words each */
  ptrdiff_t *mark;     /* FFT stage: dft_length+1 difference counts */
  fifo_t out[2];       /* direct-form stage outputs */
  unsigned checked;    /* out[] growth is charged (checked stage) */
} rate_pair_work;

static void pair_work_destroy(rate_pair_work *w)
{
  if (!w) return;
  lsx_dsd_free(w->in[0]);lsx_dsd_free(w->in[1]);
  lsx_dsd_free(w->blk[0]);lsx_dsd_free(w->blk[1]);lsx_dsd_free(w->mark);
  for (unsigned i=0;i<2;++i) {
    if (w->checked) lsx_dsd_memory_release(w->out[i].allocation);
    lsx_fifo_delete(&w->out[i]);
  }
  lsx_dsd_free(w);
}

static int pair_work_reserve(rate_pair_work *w,size_t n)
{
  size_t cap=w->cap?w->cap:1024;
  double *a,*b;
  if (n<=w->cap) return 1;
  while (cap<n) {
    if (cap>SIZE_MAX/2/sizeof(double)) return 0;
    cap*=2;
  }
  a=lsx_dsd_malloc(cap*sizeof(double));b=lsx_dsd_malloc(cap*sizeof(double));
  if (!a || !b) {lsx_dsd_free(a);lsx_dsd_free(b);return 0;}
  lsx_dsd_free(w->in[0]);lsx_dsd_free(w->in[1]);
  w->in[0]=a;w->in[1]=b;w->cap=cap;
  return 1;
}

static rate_pair_work *pair_work_create(const stage_t *st)
{
  rate_pair_work *w=lsx_dsd_calloc(1,sizeof(*w));
  if (!w) return NULL;
  lsx_fifo_create(&w->out[0],sizeof(sample_t));
  lsx_fifo_create(&w->out[1],sizeof(sample_t));
  if (st->fn==dft_stage_fn) {
    const size_t n=(size_t)st->shared->dft_filter[st->dft_filter_num].dft_length;
    w->blk[0]=lsx_dsd_malloc(n*sizeof(double));
    w->blk[1]=lsx_dsd_malloc(n*sizeof(double));
    w->mark=lsx_dsd_malloc((n+1)*sizeof(*w->mark));
    if (!w->blk[0] || !w->blk[1] || !w->mark || !pair_work_reserve(w,n)) {
      pair_work_destroy(w);return NULL;
    }
  }
  return w;
}

static int pair_word_differs(double a,double b)
{
  uint64_t x,y;
  memcpy(&x,&a,sizeof(x));memcpy(&y,&b,sizeof(y));
  return x!=y;
}

/* Split n pair words. Returns nonzero when any continued word differs. */
static int pair_split(const lsx_rate_pair *v,size_t n,double *r,double *c)
{
  int dirty=0;
  for (size_t i=0;i<n;++i) {
    r[i]=v[i].reference;c[i]=v[i].continued;
    dirty|=pair_word_differs(r[i],c[i]);
  }
  return dirty;
}

/* Mark the kept outputs of one block whose literal support contains a
 * differing input word. Window word j sits at upsampled position
 * pos(j) = remL0 + j*L (zero-stuffed time domain) or j*L (F-domain
 * replication, where remL does not place words). Output o is the
 * convolution at upsampled position a(o) = base + o*stride over
 * positions a(o)..a(o)+overlap. */
static void pair_dft_marks(const stage_t *p,rate_pair_work *w,size_t window,
    size_t kept,int remL0,int remM0,int overlap)
{
  const int64_t L=p->L,step=p->step.parts.integer;
  const int64_t base=step>1?remM0:0;
  const int64_t stride=step>0?step:(int64_t)1<<-step;
  const int64_t first=lsx_is_power_of_2(p->L)?0:remL0;
  ptrdiff_t *m=w->mark;
  for (size_t k=0;k<=kept;++k) m[k]=0;
  for (size_t j=0;j<window;++j) {
    int64_t pos,lo,hi;
    if (!pair_word_differs(w->in[0][j],w->in[1][j])) continue;
    pos=first+(int64_t)j*L;
    /* base+o*stride in [pos-overlap,pos] */
    lo=pos-overlap-base;
    lo=lo<=0?0:(lo+stride-1)/stride;
    if (pos<base) continue;
    hi=(pos-base)/stride;
    if (hi>(int64_t)kept-1) hi=(int64_t)kept-1;
    if (lo>hi) continue;
    ++m[lo];--m[hi+1];
  }
  for (size_t k=1;k<kept;++k) m[k]+=m[k-1];
}

static void dft_pair_run(stage_t *p,fifo_t *output_fifo,size_t blocks)
{
  rate_pair_work *w=p->pair_work;
  dft_filter_t const *f=&p->shared->dft_filter[p->dft_filter_num];
  int const overlap=f->num_taps-1;
  const size_t length=(size_t)f->dft_length;
  size_t num_in=lsx_fifo_occupancy(&p->fifo);

  while (blocks && p->remL + p->L * num_in >= f->dft_length) {
    size_t kept,window;
    int dirty,remL0=p->remL,remM0=p->remM;
    lsx_rate_pair *out;
    --blocks;
    div_t divd=div(f->dft_length-overlap-p->remL+p->L-1,p->L);
    window=lsx_is_power_of_2(p->L)?length/(size_t)p->L:
        (length-(size_t)p->remL+(size_t)p->L-1)/(size_t)p->L;
    if (!w || window>num_in || window>w->cap) {p->failed=1;return;}
    dirty=pair_split(lsx_fifo_read_ptr(&p->fifo),window,w->in[0],w->in[1]);
    out=(lsx_rate_pair *)stage_reserve(p,output_fifo,f->dft_length);
    if (p->failed) return;
    lsx_fifo_read(&p->fifo,divd.quot,NULL);
    num_in-=divd.quot;
    kept=dft_block(p,w->in[0],w->blk[0],divd.rem);
    if (dirty) {
      const int remL1=p->remL,remM1=p->remM;
      p->remL=remL0;p->remM=remM0;
      if (dft_block(p,w->in[1],w->blk[1],divd.rem)!=kept ||
          p->remL!=remL1 || p->remM!=remM1) {p->failed=1;return;}
      pair_dft_marks(p,w,window,kept,remL0,remM0,overlap);
      for (size_t k=0;k<kept;++k)
        out[k]=(lsx_rate_pair){w->blk[0][k],w->mark[k]?w->blk[1][k]:w->blk[0][k]};
    } else for (size_t k=0;k<kept;++k)
      out[k]=(lsx_rate_pair){w->blk[0][k],w->blk[0][k]};
    if (p->edge_discard) { /* decoder prefix alignment, as dft_stage_run */
      const size_t drop=min(kept,p->edge_discard);
      memmove(out,out+drop,(kept-drop)*sizeof(*out));
      kept-=drop;p->edge_discard-=drop;
    }
    for (size_t k=0;k<kept && p->ref_zero;++k,--p->ref_zero) out[k].reference=0.;
    lsx_fifo_trim_by(output_fifo,length-kept);
  }
}

/* Stage state other than its FIFO, as advanced by a stage function. */
static int pair_state_equal(const stage_t *a,const stage_t *b)
{
  return a->at.all==b->at.all && a->remL==b->remL && a->remM==b->remM &&
      a->exact_phase==b->exact_phase && a->failed==b->failed &&
      (!a->use_hi_prec_clock || a->at.hi_prec_clock==b->at.hi_prec_clock);
}

static void direct_pair_run(stage_t *p,fifo_t *output_fifo)
{
  rate_pair_work *w=p->pair_work;
  const size_t n=lsx_fifo_occupancy(&p->fifo);
  size_t used,made;
  stage_t r,c;
  const sample_t *a,*b;
  lsx_rate_pair *out;
  int dirty;
  if (!w || !pair_work_reserve(w,n)) {p->failed=1;return;}
  dirty=pair_split(lsx_fifo_read_ptr(&p->fifo),n,w->in[0],w->in[1]);
  r=*p;
  r.fifo=(fifo_t){(char *)w->in[0],w->cap*sizeof(double),sizeof(double),0,n*sizeof(double)};
  r.fn(&r,&w->out[0]);
  if (r.failed) {p->failed=1;return;}
  used=n-lsx_fifo_occupancy(&r.fifo);made=lsx_fifo_occupancy(&w->out[0]);
  if (dirty) {
    c=*p;
    c.fifo=(fifo_t){(char *)w->in[1],w->cap*sizeof(double),sizeof(double),0,n*sizeof(double)};
    c.fn(&c,&w->out[1]);
    if (c.failed || n-lsx_fifo_occupancy(&c.fifo)!=used ||
        lsx_fifo_occupancy(&w->out[1])!=made || !pair_state_equal(&r,&c)) {
      p->failed=1;return;
    }
  }
  out=(lsx_rate_pair *)stage_reserve(p,output_fifo,made);
  if (p->failed) return;
  a=lsx_fifo_read(&w->out[0],made,NULL);
  b=dirty?lsx_fifo_read(&w->out[1],made,NULL):a;
  for (size_t k=0;k<made;++k) out[k]=(lsx_rate_pair){a[k],b[k]};
  /* r is copied back into *p below: count the prefix there */
  for (size_t k=0;k<made && r.ref_zero;++k,--r.ref_zero) out[k].reference=0.;
  lsx_fifo_read(&p->fifo,used,NULL);
  {
    fifo_t keep=p->fifo;
    *p=r;p->fifo=keep;
  }
}

/* One stage of the private finite SRC, paired or not. */
static void rate_stage_run(stage_t *s,size_t blocks)
{
  if (!s->paired) {
    if (blocks==SIZE_MAX) s->fn(s,&(s+1)->fifo);
    else dft_stage_run(s,&(s+1)->fifo,blocks);
  } else if (s->fn==dft_stage_fn) dft_pair_run(s,&(s+1)->fifo,blocks);
  else direct_pair_run(s,&(s+1)->fifo);
}

#include "rate_filters.h"

typedef struct {
  double     factor;
  int64_t    samples_in, samples_out, samples_out_max;
  int        num_stages;
  stage_t    * stages;
  sox_sample_t *lpc_buffer;
  size_t     lpc_length, lpc_trim, lpc_count, lpc_inratio;
  int checked;
  /* Zero-spill pairing (OI-W2-02): the reference stream's edge history
   * and extension (R15 Vorbis LPC), and conversion scratch. */
  sox_sample_t *lpc_ref;
  double     *scratch[2];
  size_t     scratch_cap;
} rate_t;

#define pre_stage       p->stages[shift]
#define arb_stage       p->stages[shift + have_pre_stage]
#define post_stage      p->stages[shift + have_pre_stage + have_arb_stage]
#define have_pre_stage  (preM  * preL  != 1)
#define have_arb_stage  (arbM * arbL != 1 || exact_arb_required)
#define have_post_stage (postM * postL != 1)

#define TO_3dB(a)       ((1.6e-6*a-7.5e-4)*a+.646)
#define LOW_Q_BW0_PC    (67 + 5 / 8.)

typedef enum {
  rolloff_none, rolloff_small /* <= 0.01 dB */, rolloff_medium /* <= 0.35 dB */
} rolloff_t;

static size_t local_gcd(size_t a, size_t b)
{
  size_t res = ((a < b) ? a : b);
  while (res > 0) {
    if ((a % res == 0) && (b % res == 0)) {
      break;
    }
    res--;
  }
  return res;
}

static void calc_optimal_lpc_buffer_sizes(size_t inrate, size_t outrate, size_t *in_len, size_t *out_len, size_t *in_ratio)
{
  const size_t gcd = local_gcd(inrate, outrate);
  const size_t in = inrate / gcd;
  const size_t out = outrate / gcd;
  const size_t c = max((inrate / 20) / in, 1); /* try to get ~50 ms extrapolation buffer */
  *in_len = c * in;
  *out_len = c * out;
  *in_ratio = (int)in;
}

static int lpc_length(int samples, int ideallength, int in_ratio)
{
  int c;

  if (samples >= ideallength) return ideallength;
  c = max(samples / in_ratio, 1);
  return min(c * in_ratio, samples);
}

static void extend_signal_out(sox_sample_t *x, int before, int after, int channels)
{
  sample_t *window;
  double *work, *pred, *wb; /* binary64 whatever sample_t is */
  int i, c;

  if (after == 0) return;
  work = (double *)calloc((size_t)before + (size_t)after, sizeof(double));
  window = (sample_t *)malloc(after * sizeof(sample_t));
  pred = (double *)malloc((size_t)after * sizeof(double));
  wb = (double *)malloc(lsx_dsd_edge_work_doubles((size_t)before, (size_t)after) *
                        sizeof(double));
  if (!work || !window) {
    for (i = 0; i < after * channels; i++) x[i] = 0;
    free(work); free(window); free(pred); free(wb);
    return;
  }

  {
#if PCM_F64_NATIVE_ENABLED
    const sample_t LPC_GOERTZEL_CONST = (sample_t)(2.0 * dsd_compat_cos(M_PI / after));
#else
    const sample_t LPC_GOERTZEL_CONST = (sample_t)(2.0 * cos(M_PI / after));
#endif
    /* Generate Window using a resonating IIR aka Goertzel's algorithm. */
    sample_t m0 = 1, m1 = 0.5 * LPC_GOERTZEL_CONST;
    sample_t a1 = LPC_GOERTZEL_CONST;
    window[0] = 1;
    for (i = 1; i < after; i++) {
      window[i] = a1 * m0 - m1;
      m1 = m0;
      m0 = window[i];
    }
    for (i = 0; i < after; i++) window[i] = 0.5 + 0.5 * window[i];
  }
  for (c = 0; c < channels; c++) {
    for (i = 0; i < before; ++i) work[i] = (double)x[(i - before) * channels + c] / (double)(1ul << 31ul);
    /* Tapered, double-double linear prediction (dsd_edge.c) in place of the
     * unwindowed Vorbis LPC (its own FIXME: "Apply a window to the input"),
     * whose leakage and -120 dB floor limit the extension's accuracy. */
    if (pred && wb && lsx_dsd_edge_predict_f64(work, (size_t)before, 1,
            LSX_DSD_EDGE_END, pred, (size_t)after, wb))
      for (i = 0; i < after; i++) work[i + before] = pred[i];
    else
      for (i = 0; i < after; i++) work[i + before] = 0;
    for (i = 0; i < after; i++) {
      const double v = work[i + before] * (double)(1ul << 31ul) * window[i];
      /* saturate: the cast is undefined outside the int32 range */
      x[i * channels + c] = v >= (double)SOX_SAMPLE_MAX ? SOX_SAMPLE_MAX :
          v <= (double)SOX_SAMPLE_MIN ? SOX_SAMPLE_MIN : (sox_sample_t)v;
    }
  }
  free(work);
  free(pred);
  free(wb);
  free(window);
}

/* Reference edge extension for the zero-spill pair (owner decision
 * 2026-12-28, "R15-C"): the pre-edge-fix (R15 52bb95f7) unwindowed Vorbis
 * LPC, order up to 512, with R15's raised-cosine fade. Only the reference
 * words use it; the continued words use extend_signal_out above. Its result
 * must stay bit-identical to R15's: change nothing here but the int32
 * saturation, which R15 left undefined outside the int32 range. */
static void vorbis_lpc_from_data(sample_t *data, sample_t *lpci, int n, int m, int stride)
{
  double *aut = (double *)malloc((m + 1) * sizeof(double));
  double *lpc = (double *)malloc((m) * sizeof(double));
  double error;
  double epsilon;
  int i, j;
  if (!aut || !lpc) {
    free(lpc); free(aut);
    return;
  }

  /* FIXME: Apply a window to the input. */
  /* autocorrelation, p+1 lag coefficients */
  j = m + 1;
  while (j--) {
    double d = 0; /* double needed for accumulator depth */
    for (i = j; i < n; i++) d += (double)data[i * stride] * data[(i - j) * stride];
    aut[j] = d;
  }

  /* Apply lag windowing (better than bandwidth expansion) */
  if (m <= 64) {
    for (i = 1; i <= m; i++) {
      /* Approximate this gaussian for low enough order. */
      /* aut[i] *= exp(-.5*(2*M_PI*.002*i)*(2*M_PI*.002*i));*/
      aut[i] -= aut[i] * (0.008f * 0.008f) * i * i;
    }
  }
  /* Generate lpc coefficients from autocorr values */

  /* set our noise floor to about -200dB */
  error = aut[0] * (1. + 1e-12);
  epsilon = 1e-11 * aut[0] + 1e-12;

  for (i = 0; i < m; i++) {
    double r = -aut[i + 1];

    if (error < epsilon) {
      memset(lpc + i, 0, (m - i) * sizeof(*lpc));
      goto done;
    }

    /* Sum up this iteration's reflection coefficient; note that in
       Vorbis we don't save it.  If anyone wants to recycle this code
       and needs reflection coefficients, save the results of 'r' from
       each iteration. */

    for (j = 0; j < i; j++) r -= lpc[j] * aut[i - j];
    r /= error;

    /* Update LPC coefficients and total error */

    lpc[i] = r;
    for (j = 0; j < i / 2; j++) {
      double tmp = lpc[j];

      lpc[j] += r * lpc[i - 1 - j];
      lpc[i - 1 - j] += r * tmp;
    }
    if (i & 1) lpc[j] += lpc[j] * r;

    error *= 1. - r * r;
  }

done:

  /* slightly damp the filter */
  if (m <= 64) {
    const double g = .999;
    double damp = g;
    for (j = 0; j < m; j++) {
      lpc[j] *= damp;
      damp *= g;
    }
  }

  for (j = 0; j < m; j++) lpci[j] = (sample_t)lpc[j];

  free(lpc);
  free(aut);
}

static void extend_signal_out_r15(sox_sample_t *x, int before, int after, int channels)
{
  sample_t *work, *window, *lpc;
  int lpc_order = 512;
  int i, c;

  if (after == 0) return;
  if ((before - 1) / 2 < lpc_order) lpc_order = (before - 1) / 2;
  work = (sample_t *)malloc((before + after) * sizeof(sample_t));
  window = (sample_t *)malloc(after * sizeof(sample_t));
  lpc = (sample_t *)malloc((lpc_order > 0 ? lpc_order : 1) * sizeof(sample_t));
  if (before < 2 * lpc_order || !work || !window || !lpc) { /* was 4 */
    for (i = 0; i < after * channels; i++) x[i] = 0;
    if (!work || !window || !lpc) {
      free(work); free(lpc); free(window);
      return;
    }
  }

  {
#if PCM_F64_NATIVE_ENABLED
    const sample_t LPC_GOERTZEL_CONST = (sample_t)(2.0 * dsd_compat_cos(M_PI / after));
#else
    const sample_t LPC_GOERTZEL_CONST = (sample_t)(2.0 * cos(M_PI / after));
#endif
    /* Generate Window using a resonating IIR aka Goertzel's algorithm. */
    sample_t m0 = 1, m1 = 0.5 * LPC_GOERTZEL_CONST;
    sample_t a1 = LPC_GOERTZEL_CONST;
    window[0] = 1;
    for (i = 1; i < after; i++) {
      window[i] = a1 * m0 - m1;
      m1 = m0;
      m0 = window[i];
    }
    for (i = 0; i < after; i++) window[i] = 0.5 + 0.5 * window[i];
  }
  for (c = 0; c < channels; c++) {
    for (i = 0; i < before; ++i) work[i] = (sample_t)x[(i - before) * channels + c] / (sample_t)(1ul << 31ul);
    vorbis_lpc_from_data(work, lpc, before, lpc_order, 1);
    for (i = 0; i < after; i++) {
      sample_t sum = 0;
      int j;

      for (j = 0; j < lpc_order; j++) sum -= work[before + i - j - 1] * lpc[j];
      work[i + before] = sum;
    }
    for (i = 0; i < after; i++) {
      const sample_t v = work[i + before] * (sample_t)(1ul << 31ul) * window[i];
      x[i * channels + c] = v >= (sample_t)SOX_SAMPLE_MAX ? SOX_SAMPLE_MAX :
          v <= (sample_t)SOX_SAMPLE_MIN ? SOX_SAMPLE_MIN : (sox_sample_t)v;
    }
  }
  free(work);
  free(lpc);
  free(window);
}

static void extend_signal_in_with(sox_sample_t *x, int before, int after, int channels,
    void (*extend_out)(sox_sample_t *, int, int, int));

static void extend_signal_in(sox_sample_t *x, int before, int after, int channels)
{
  extend_signal_in_with(x, before, after, channels, extend_signal_out);
}

static void extend_signal_in_r15(sox_sample_t *x, int before, int after, int channels)
{
  extend_signal_in_with(x, before, after, channels, extend_signal_out_r15);
}

static void extend_signal_in_with(sox_sample_t *x, int before, int after, int channels,
    void (*extend_out)(sox_sample_t *, int, int, int))
{
  sox_sample_t *rev;
  int i, c;

  if (after == 0) return;
  rev = (sox_sample_t *)malloc((before + after) * channels * sizeof(sox_sample_t));
  if (!rev) {
    for (i = 0; i < after * channels; ++i) x[i - after * channels] = 0;
    return;
  }
  for (c = 0; c < channels; c++) {
    for (i = 0; i < before; i++) {
      rev[i * channels + c] = x[(before - i - 1) * channels + c];
    }
  }

  extend_out(rev + before * channels, before, after, channels);

  for (c = 0; c < channels; c++) {
    for (i = 0; i < after; i++) {
      x[(i - after) * channels + c] = rev[(before + after - i - 1) * channels + c];
    }
  }

  free(rev);
}

static int rate_init(
  /* Private work areas (to be supplied by the client):                       */
  rate_t * p,                /* Per audio channel.                            */
  rate_shared_t * shared,    /* Between channels (undergoing same rate change)*/

  /* Public parameters:                                             Typically */
  sox_rate_t inrate,         /* Input samplerate                              */
  sox_rate_t outrate,        /* Output samplerate                             */
  /*double factor,*/         /* Input rate divided by output rate.            */
  double bits,               /* Required bit-accuracy (pass + stop)  16|20|28 */
  double phase,              /* Linear/minimum etc. filter phase.       50    */
  double bw_pc,              /* Pass-band % (0dB pt.) to preserve.   91.3|98.4*/
  double anti_aliasing_pc,   /* % bandwidth without aliasing            100   */
  rolloff_t rolloff,         /* Pass-band roll-off                    small   */
  sox_bool maintain_3dB_pt,  /*                                        true   */

  /* Primarily for test/development purposes:                                 */
  sox_bool use_hi_prec_clock,/* Increase irrational ratio accuracy.   false   */
  int interpolator,          /* Force a particular coef interpolator.   -1    */
  int max_coefs_size,        /* k bytes of coefs to try to keep below.  400   */
  sox_bool noSmallIntOpt,    /* Disable small integer optimizations.  false   */
  sox_bool disable_lpc,     /* Private P07: zero boundary, never LPC.        */
  sox_bool exact_encoder_clock,
  int checked)
{
  double factor = (outrate != 0) ? (double)inrate / (double)outrate : 0;
  double att = (bits + 1) * linear_to_dB(2.), attArb = att;    /* pass + stop */
  double tbw0 = 1 - bw_pc / 100, Fs_a = 2 - anti_aliasing_pc / 100;
  double arbM = factor, tbw_tighten = 1;
  int n = 0, i, preL = 1, preM = 1, shift = 0, arbL = 1, postL = 1, postM = 1;
  sox_bool upsample = sox_false, rational = sox_false, iOpt = !noSmallIntOpt;
  int mode = rolloff > rolloff_small? factor > 1 || bw_pc > LOW_Q_BW0_PC :
    ceil(2 + (bits - 17) / 4);
  stage_t * s;
  int err, exact_arb_required=0;
  uint64_t exact_n=0,exact_d=0;

  assert(factor > 0);
  assert(!bits || (15 <= bits && bits <= 33));
  assert(0 <= phase && phase <= 100);
  assert(53 <= bw_pc && bw_pc <= 100);
  assert(85 <= anti_aliasing_pc && anti_aliasing_pc <= 100);

  p->checked=checked;
  p->factor = factor;
  if (bits) while (!n++) {                               /* Determine stages: */
    int try, L, M, x, maxL = interpolator > 0? 1 : mode? 2048 :
      ceil(max_coefs_size * 1000. / (U100_l * sizeof(sample_t)));
    double d, epsilon = 0, frac;
    upsample = arbM < 1;
    for (i = arbM * .5, shift = 0; i >>= 1; arbM *= .5, ++shift);
    preM = upsample || (arbM > 1.5 && arbM < 2);
    postM = 1 + (arbM > 1 && preM), arbM /= postM;
    preL = 1 + (!preM && arbM < 2) + (upsample && mode), arbM *= preL;
    if (exact_encoder_clock && !rate_exact_step((uint32_t)inrate,(uint32_t)outrate,shift,preL,preM,postL,postM,&exact_n,&exact_d)) return SOX_EINVAL;
    if ((frac = arbM - (int)arbM))
      epsilon = fabs((uint32_t)(frac * MULT32 + .5) / (frac * MULT32) - 1);
    rational = !frac && (!exact_encoder_clock || rate_exact_equal(exact_n,exact_d,(uint64_t)arbM,1));
    for (i = 1; frac && i <= maxL && !rational; ++i) {
      d = frac * i, try = d + .5;
      if ((rational = fabs(try / d - 1) <= epsilon &&
           (!exact_encoder_clock || rate_exact_equal(exact_n,exact_d,(uint64_t)i*(uint64_t)arbM+(uint64_t)try,(uint64_t)i)))) {    /* No long doubles! */
        if (try == i)
          arbM = ceil(arbM), shift += arbM > 2, arbM /= 1 + (arbM > 2);
        else arbM = i * (int)arbM + try, arbL = i;
      }
    }
    L = preL * arbL, M = arbM * postM, x = (L|M)&1, L >>= !x, M >>= !x;
    if (iOpt && postL == 1 && (d = preL * arbL / arbM) > 4 && d != 5) {
      for (postL = 4, i = d / 16; i >>= 1; postL <<= 1);
      lsx_debug("postL=%d", postL);
      arbM = arbM * postL / arbL / preL, arbL = 1, n = 0;
    } else if (rational && (max(L, M) < 3 + 2 * iOpt || L * M < 6 * iOpt))
      preL = L, preM = M, arbM = arbL = postM = 1;
    if (!mode && (!rational || !n))
      ++mode, n = 0;
  }

  if (exact_encoder_clock) {
    if (!rate_exact_step((uint32_t)inrate,(uint32_t)outrate,shift,preL,preM,postL,postM,&exact_n,&exact_d)) return SOX_EINVAL;
    exact_arb_required=exact_n!=exact_d;
  }
  p->num_stages = shift + have_pre_stage + have_arb_stage + have_post_stage;

  if (!p->num_stages)
    return SOX_SUCCESS;

  if ((size_t)inrate == 0) {
    lsx_fail("input sample rate is %g", inrate);
    return SOX_EOF;
  }

  if (!disable_lpc)
    calc_optimal_lpc_buffer_sizes((size_t)inrate, (size_t)outrate, &p->lpc_length, &p->lpc_trim, &p->lpc_inratio);
  if (p->lpc_length > 0) {
    p->lpc_buffer = (sox_sample_t *)malloc(p->lpc_length * 2 * sizeof(sox_sample_t));
    if (!p->lpc_buffer) return SOX_ENOMEM;
    if (shared->paired) {
      p->lpc_ref = (sox_sample_t *)malloc(p->lpc_length * 2 * sizeof(sox_sample_t));
      if (!p->lpc_ref) return SOX_ENOMEM;
    }
  }
  p->lpc_count = 0;
  p->samples_out_max = 0;

  if (checked) {
    p->stages=lsx_dsd_calloc((size_t)p->num_stages+1,sizeof(*p->stages));
    if (!p->stages) return SOX_ENOMEM;
  } else lsx_vcalloc(p->stages, p->num_stages + 1);
  for (i = 0; i < p->num_stages; ++i)
    p->stages[i].shared = shared;

  if ((n = p->num_stages) > 1) {                              /* Att. budget: */
    if (have_arb_stage)
      att += linear_to_dB(2.), attArb = att, --n;
    att += linear_to_dB((double)n);
  }

  for (n = 0; n + 1u < array_length(half_firs) && att > half_firs[n].att; ++n);
  for (i = 0, s = p->stages; i < shift; ++i, ++s) {
    s->fn = half_firs[n].fn;
    s->pre_post = 4 * half_firs[n].num_coefs;
    s->preload = s->pre = s->pre_post >> 1;
  }

  if (have_pre_stage) {
    if (maintain_3dB_pt && have_post_stage) {    /* Trans. bands overlapping. */
      double tbw3 = tbw0 * TO_3dB(att);               /* TODO: consider Fs_a. */
      double x = ((2.1429e-4 - 5.2083e-7 * att) * att - .015863) * att + 3.95;
      x = att * pow((tbw0 - tbw3) / (postM / (factor * postL) - 1 + tbw0), x);
      if (x > .035) {
        tbw_tighten = ((4.3074e-3 - 3.9121e-4 * x) * x - .040009) * x + 1.0014;
        lsx_debug("x=%g tbw_tighten=%g", x, tbw_tighten);
      }
    }
    err = dft_stage_init(0, 1 - tbw0 * tbw_tighten, Fs_a,
        preM ? max(preL, preM) : arbM / arbL,
        att, phase, &pre_stage, preL, max(preM, 1),checked);
    if (err)
      return err;
  }

  if (!bits) {                                  /* Quick and dirty arb stage: */
    arb_stage.fn = cubic_stage_fn;
    arb_stage.step.all = arbM * MULT32 + .5;
    arb_stage.pre_post = max(3, arb_stage.step.parts.integer);
    arb_stage.preload = arb_stage.pre = 1;
    arb_stage.out_in_ratio = MULT32 * arbL / arb_stage.step.all;
  }
  else if (have_arb_stage) {                     /* Higher quality arb stage: */
    poly_fir_t const * f = &poly_firs[6*(upsample + !!preM) + mode - !upsample];
    int order, num_coefs = f->interp[0].scalar, phase_bits, phases, coefs_size;
    double x = .5, at, Fp, Fs, Fn, mult = upsample? 1 : arbL / arbM;
    poly_fir1_t const * f1;

    Fn = !upsample && preM? x = arbM / arbL : 1;
    Fp = !preM? mult : mode? .5 : 1;
    Fs = 2 - Fp;           /* Ignore Fs_a; it would have little benefit here. */
    Fp *= 1 - tbw0;
    if (rolloff > rolloff_small && mode)
      Fp = !preM? mult * .5 - .125 : mult * .05 + .1;
    else if (rolloff == rolloff_small)
      Fp = Fs - (Fs - .148 * x - Fp * .852) * (.00813 * bits + .973);

    i = (interpolator < 0? !rational : max(interpolator, !rational)) - 1;
    do {
      f1 = &f->interp[++i];
      assert(f1->fn);
      if (i)
        arbM /= arbL, arbL = 1, rational = sox_false;
      phase_bits = ceil(f1->scalar + log(mult)/log(2.));
      phases = !rational? (1 << phase_bits) : arbL;
      if (!f->interp[0].scalar) {
        int phases0 = max(phases, 19), n0 = 0;
        lsx_design_lpf(Fp, Fs, -Fn, attArb, &n0, phases0, f->beta);
        num_coefs = n0 / phases0 + 1, num_coefs += num_coefs & !preM;
      }
      if ((num_coefs & 1) && rational && (arbL & 1))
        phases <<= 1, arbL <<= 1, arbM *= 2;
      at = arbL * .5 * (num_coefs & 1);
      order = i + (i && mode > 4);
      coefs_size = num_coefs4 * phases * (order + 1) * sizeof(sample_t);
    } while (interpolator < 0 && i < 2 && f->interp[i+1].fn &&
        coefs_size / 1000 > max_coefs_size);

    if (!arb_stage.shared->poly_fir_coefs) {
      int num_taps = num_coefs * phases - 1;
      raw_coef_t * coefs = checked?lsx_design_lpf_checked(
          Fp,Fs,Fn,attArb,&num_taps,phases,f->beta):lsx_design_lpf(
          Fp, Fs, Fn, attArb, &num_taps, phases, f->beta);
      if (!coefs) return SOX_ENOMEM;
      arb_stage.shared->poly_fir_coefs = prepare_coefs(
          coefs, num_coefs, phases, order, 1,checked);
      lsx_debug("fir_len=%i phases=%i coef_interp=%i size=%s",
          num_coefs, phases, order, lsx_sigfigs3((double)coefs_size));
      if (checked) lsx_dsd_free(coefs); else free(coefs);
      if (!arb_stage.shared->poly_fir_coefs) return SOX_ENOMEM;
    }
    arb_stage.fn = f1->fn;
    arb_stage.pre_post = num_coefs4 - 1;
    arb_stage.preload = (num_coefs - 1) >> 1;
    arb_stage.n = num_coefs4;
    arb_stage.phase_bits = phase_bits;
    arb_stage.L = arbL;
    arb_stage.use_hi_prec_clock = mode > 1 && use_hi_prec_clock && !rational;
    if (arb_stage.use_hi_prec_clock) {
      arb_stage.at.hi_prec_clock = at;
      arb_stage.step.hi_prec_clock = arbM;
      arb_stage.out_in_ratio = arbL / arb_stage.step.hi_prec_clock;
    } else {
      arb_stage.at.all = at * MULT32 + .5;
      arb_stage.step.all = arbM * MULT32 + .5;
      arb_stage.out_in_ratio = MULT32 * arbL / arb_stage.step.all;
      if (exact_encoder_clock && !rational &&
          !rate_exact_equal(exact_n,exact_d,(uint64_t)arb_stage.step.all,UINT64_C(1)<<32)) {
        /* Initial interpolation phase is either zero or one half. */
        assert(arbL==1 && (at==0. || at==.5));
        if (at==.5 && (exact_d&1)) {
          if (exact_n>UINT64_MAX/2 || exact_d>UINT64_MAX/2) return SOX_EINVAL;
          exact_n*=2;exact_d*=2;
        }
        arb_stage.exact_num=exact_n;arb_stage.exact_den=exact_d;
        arb_stage.exact_phase=at==.5?exact_d/2:0;
        arb_stage.out_in_ratio=(double)exact_d/(double)exact_n;
      }
    }
  }

  if (have_post_stage) {
    err = dft_stage_init(1, 1 - (1 - (1 - tbw0) *
        (upsample? factor * postL / postM : 1)) * tbw_tighten, Fs_a,
        (double)max(postL, postM), att, phase, &post_stage, postL, postM,checked);
    if (err)
      return err;
  }

  /* F-domain replication places words at j*L, independently of remL.
   * Non-linear phase can give 0 < remL < L.  Since dft_length is
   * divisible by L, remL + L*num_in >= dft_length still implies a
   * complete dft_length/L-word window.  Retain the original hop and
   * remL; pair_dft_marks already uses j*L for this branch. */
  if (shared->paired) for (i=0;i<p->num_stages;++i) {
    stage_t *st=&p->stages[i];
    if (!(st->pair_work=pair_work_create(st))) return SOX_ENOMEM;
    st->pair_work->checked=checked!=0;
  }
  const size_t item_size=shared->paired?sizeof(lsx_rate_pair):sizeof(sample_t);
  for (i = 0, s = p->stages; i < p->num_stages; ++i, ++s) {
    s->paired=shared->paired!=0;
    lsx_fifo_create(&s->fifo, item_size);
    s->checked=checked!=0;
    if (checked) {
      void *initial;
      if (!lsx_fifo_reserve_checked(&s->fifo,s->preload,&initial)) return SOX_ENOMEM;
      if (s->preload) memset(initial,0,item_size*s->preload);
    } else memset(lsx_fifo_reserve(&s->fifo, s->preload), 0, item_size*s->preload);
    lsx_debug("%5i|%-5i preload=%i remL=%i",
        (int)s->pre, (int)(s->pre_post - s->pre), (int)s->preload, s->remL);
  }
  s->paired=shared->paired!=0;
  lsx_fifo_create(&s->fifo,item_size);

  return SOX_SUCCESS;
}

static void rate_process(rate_t * p)
{
  stage_t * stage = p->stages;
  int i;

  for (i = 0; i < p->num_stages; ++i, ++stage)
    rate_stage_run(stage, SIZE_MAX); /* stage->fn unless paired */
}

/* A paired stage's scratch allocation can fail; the stage then stops. */
static int rate_failed(rate_t const * p)
{
  int i;
  for (i = 0; i < p->num_stages; ++i) if (p->stages[i].failed) return 1;
  return 0;
}

static sample_t * rate_input(rate_t * p, sample_t const * samples, size_t n)
{
  p->samples_in += n;
  return lsx_fifo_write(&p->stages[0].fifo, (int)n, samples);
}

static sample_t const * rate_output(rate_t * p, sample_t * samples, size_t * n)
{
  fifo_t * fifo = &p->stages[p->num_stages].fifo;
  p->samples_out += *n = min(*n, (size_t)lsx_fifo_occupancy(fifo));
  return lsx_fifo_read(fifo, (int)*n, samples);
}

static void rate_flush(rate_t * p)
{
  fifo_t * fifo = &p->stages[p->num_stages].fifo;
  int64_t samples_out = p->samples_in / p->factor + .5;
  size_t remaining = samples_out > p->samples_out ?
      (size_t)(samples_out - p->samples_out) : 0;
  void * buff;

  /* While the start trim is still pending (only for very short input), the
   * queued outputs must also cover the outputs it will skip; otherwise the
   * trim below discards real output. */
  if (p->lpc_trim > 0) {
    const size_t owed = p->samples_out_max > p->samples_out ?
        (size_t)(p->samples_out_max - p->samples_out) : 0;
    if (remaining < p->lpc_trim + owed) remaining = p->lpc_trim + owed;
  }

  buff = lsx_calloc(1024, p->stages[0].fifo.item_size);

  if (remaining > 0) {
    while ((size_t)lsx_fifo_occupancy(fifo) < remaining) {
      rate_input(p, buff, (size_t) 1024);
      rate_process(p);
    }
    lsx_fifo_trim_to(fifo, (int)remaining);
    p->samples_in = 0;
  }
  free(buff);
}

static void rate_close_owned(rate_t * p,int release_coefs)
{
  rate_shared_t *shared;
  int i;

  if (!p->num_stages)
    return;

  free(p->lpc_buffer);
  free(p->lpc_ref);
  free(p->scratch[0]);
  free(p->scratch[1]);
  p->lpc_buffer = p->lpc_ref = NULL;
  p->scratch[0] = p->scratch[1] = NULL;

  if (!p->stages) return;
  shared = p->stages[0].shared;

  for (i = 0; i <= p->num_stages; ++i) {
    size_t capacity=p->stages[i].fifo.allocation;
    lsx_fifo_delete(&p->stages[i].fifo);
    if (p->checked) lsx_dsd_memory_release(capacity);
    pair_work_destroy(p->stages[i].pair_work);
  }
  if (release_coefs) {
    if (p->checked) {
      lsx_dsd_free(shared->dft_filter[0].coefs);
      lsx_dsd_free(shared->dft_filter[1].coefs);
      lsx_dsd_free(shared->poly_fir_coefs);
    } else {
      free(shared->dft_filter[0].coefs);
      free(shared->dft_filter[1].coefs);
      free(shared->poly_fir_coefs);
    }
  }
  if (release_coefs) memset(shared, 0, sizeof(*shared));
  if (p->checked) lsx_dsd_free(p->stages); else free(p->stages);
}

static void rate_close(rate_t *p) {rate_close_owned(p,1);}

/* Bound one scheduler batch from the actual stage geometry. A direct
 * stage leaves at most its pre/post window; an overlap-save stage leaves
 * fewer than ceil(DFT length / L) input words. Every completed DFT block
 * consumes at least floor(hop / L) and produces at most ceil(hop / M).
 * The first call may additionally contain the stage's initialized prefix.
 * Carry that larger initial occupancy through the same calculation.
 * No assumption about sample values or signal duration enters this bound. */
static int rate_prepare_pair_scratch(rate_t *p,size_t batch)
{
  for (int i=0;i<p->num_stages;++i) {
    stage_t *s=&p->stages[i];
    size_t initial=lsx_fifo_occupancy(&s->fifo),carry,n,out;
    if (s->fn==dft_stage_fn) {
      const dft_filter_t *f=&s->shared->dft_filter[s->dft_filter_num];
      size_t length=(size_t)f->dft_length,hop=length-(size_t)f->num_taps+1;
      size_t L=(size_t)s->L,M,consume,produce,blocks;
      if (!L || !hop || !s->step.parts.integer) return 0;
      if (s->step.parts.integer>0) M=(size_t)s->step.parts.integer;
      else {
        unsigned shift=(unsigned)-s->step.parts.integer;
        if (shift>=sizeof(size_t)*CHAR_BIT) return 0;
        M=(size_t)1<<shift;
      }
      carry=max(initial,length/L+!!(length%L)-1);
      if (batch>SIZE_MAX-carry) return 0;
      n=batch+carry;
      consume=hop/L;
      if (!consume) return 0;
      produce=hop/M+!!(hop%M);
      blocks=n/consume;
      if (blocks==SIZE_MAX || produce>SIZE_MAX/(blocks+1)) return 0;
      out=(blocks+1)*produce;
      /* The paired FFT workspace was allocated for the whole DFT at create. */
    } else {
      double ratio=s->out_in_ratio;
      size_t available;
      carry=max(initial,s->pre_post);
      if (batch>SIZE_MAX-carry) return 0;
      n=batch+carry;
      if (s->pair_work && !pair_work_reserve(s->pair_work,n)) return 0;
      if (!ratio) {
        /* Only the fixed half-band decimator has no out_in_ratio. */
        int half=0;
        for (size_t j=0;j<array_length(half_firs);++j)
          if (s->fn==half_firs[j].fn) half=1;
        if (!half) return 0;
        ratio=.5;
      }
      available=n>s->pre_post?n-s->pre_post:0;
      /* The original stage requests 1 + available * ratio words. Round
       * outward using the same binary64 ratio; include a second word for
       * the ceiling and arithmetic endpoint. */
      {
        double extent=ceil((double)available*ratio);
        if (!isfinite(extent) || extent<0 || extent>=(double)(SIZE_MAX-2)) return 0;
        out=(size_t)extent+2;
      }
    }
    batch=out;
  }
  return 1;
}

/*------------------------------- SoX Wrapper --------------------------------*/

typedef struct {
  sox_rate_t      out_rate;
  int             rolloff, coef_interp, max_coefs_size;
  double          bit_depth, phase, bw_0dB_pc, anti_aliasing_pc;
  sox_bool        use_hi_prec_clock, noIOpt, given_0dB_pt;
  rate_t          rate;
  rate_shared_t   shared, * shared_ptr;
  sox_bool        drain_started;
} priv_t;

static int create_rate(sox_effect_t * effp, int argc, char **argv)
{
  priv_t * p = (priv_t *) effp->priv;
  int c, quality;
  char * dummy_p;
  char const * found_at;
  char const * opts = "+i:c:b:B:A:p:Q:R:d:MILafnst" "qlmghevu";
  char const * qopts = strchr(opts, 'q');
  double rej = 0, bw_3dB_pc = 0;
  sox_bool allow_aliasing = sox_false;
  lsx_getopt_t optstate;
  lsx_getopt_init(argc, argv, opts, NULL, lsx_getopt_flag_none, 1, &optstate);

  p->coef_interp = quality = -1;
  p->rolloff = rolloff_small;
  p->phase = 50;
  p->max_coefs_size = 400;
  p->shared_ptr = &p->shared;

  while ((c = lsx_getopt(&optstate)) != -1) switch (c) {
    GETOPT_NUMERIC(optstate, 'i', coef_interp, -1, 2)
    GETOPT_NUMERIC(optstate, 'c', max_coefs_size, 100, INT_MAX)
    GETOPT_NUMERIC(optstate, 'p', phase, 0, 100)
    GETOPT_NUMERIC(optstate, 'B', bw_0dB_pc, 53, 99.5)
    GETOPT_NUMERIC(optstate, 'A', anti_aliasing_pc, 85, 100)
    GETOPT_NUMERIC(optstate, 'd', bit_depth, 15, 33)
    GETOPT_LOCAL_NUMERIC(optstate, 'b', bw_3dB_pc, 74, 99.7)
    GETOPT_LOCAL_NUMERIC(optstate, 'R', rej, 90, 200)
    GETOPT_LOCAL_NUMERIC(optstate, 'Q', quality, 0, 7)
    case 'M': p->phase =  0; break;
    case 'I': p->phase = 25; break;
    case 'L': p->phase = 50; break;
    case 'a': allow_aliasing = sox_true; break;
    case 'f': p->rolloff = rolloff_none; break;
    case 'n': p->noIOpt = sox_true; break;
    case 's': bw_3dB_pc = 99; break;
    case 't': p->use_hi_prec_clock = sox_true; break;
    default:
      if ((found_at = strchr(qopts, c)))
        quality = found_at - qopts;
      else {
        lsx_fail("invalid option `-%c'", optstate.opt);
        return lsx_usage(effp);
      }
  }
  argc -= optstate.ind, argv += optstate.ind;

  if ((unsigned)quality < 2 && (p->bw_0dB_pc || bw_3dB_pc || p->phase != 50 ||
        allow_aliasing || rej || p->bit_depth || p->anti_aliasing_pc)) {
    lsx_fail("override options only work at higher quality levels");
    return SOX_EOF;
  }
  if (quality < 0 && rej == 0 && p->bit_depth == 0)
    quality = 4;
  if (rej)
    p->bit_depth = rej / linear_to_dB(2.);
  else {
    if (quality >= 0) {
      p->bit_depth = quality? 16 + 4 * max(quality - 3, 0) : 0;
      if (quality <= 2)
        p->rolloff = rolloff_medium;
    }
    rej = p->bit_depth * linear_to_dB(2.);
  }

  if (bw_3dB_pc && p->bw_0dB_pc) {
    lsx_fail("conflicting bandwidth options");
    return SOX_EOF;
  }
  allow_aliasing |= p->anti_aliasing_pc != 0;
  if (!bw_3dB_pc && !p->bw_0dB_pc)
    p->bw_0dB_pc = quality == 1? LOW_Q_BW0_PC : 100 - 5 / TO_3dB(rej);
  else if (bw_3dB_pc && bw_3dB_pc < 85 && allow_aliasing) {
    lsx_fail("minimum allowed 3dB bandwidth with aliasing is %g%%", 85.);
    return SOX_EOF;
  }
  else if (p->bw_0dB_pc && p->bw_0dB_pc < 74 && allow_aliasing) {
    lsx_fail("minimum allowed bandwidth with aliasing is %g%%", 74.);
    return SOX_EOF;
  }
  if (bw_3dB_pc)
    p->bw_0dB_pc = 100 - (100 - bw_3dB_pc) / TO_3dB(rej);
  else {
    bw_3dB_pc = 100 - (100 - p->bw_0dB_pc) * TO_3dB(rej);
    p->given_0dB_pt = sox_true;
  }
  p->anti_aliasing_pc = p->anti_aliasing_pc? p->anti_aliasing_pc :
    allow_aliasing? bw_3dB_pc : 100;

  if (argc) {
    if ((p->out_rate = lsx_parse_frequency(*argv, &dummy_p)) <= 0 || *dummy_p) {
      lsx_fail("cannot parse frequency `%s'", *argv);
      return SOX_EOF;
    }
    argc--; argv++;
    effp->out_signal.rate = p->out_rate;
  }
  return argc? lsx_usage(effp) : SOX_SUCCESS;
}

static int start_rate(sox_effect_t * effp)
{
  priv_t * p = (priv_t *) effp->priv;
  double out_rate = p->out_rate != 0 ? p->out_rate : effp->out_signal.rate;
  int err;

  p->drain_started = sox_false;
  if (effp->in_signal.rate == out_rate)
    return SOX_EFF_NULL;

  if (effp->in_signal.mult)
    *effp->in_signal.mult *= .705; /* 1/(2/sinc(pi/3)-1); see De Soras 4.1.2 */

  effp->out_signal.channels = effp->in_signal.channels;
  effp->out_signal.rate = out_rate;
  /* Zero-spill pairing (OI-W2-02): every rate effect pairs its edge
   * extension with the R15-C reference. */
  p->shared_ptr->paired = 1;
  err = rate_init(&p->rate, p->shared_ptr, effp->in_signal.rate, out_rate,
      p->bit_depth, p->phase, p->bw_0dB_pc, p->anti_aliasing_pc, p->rolloff,
      !p->given_0dB_pt, p->use_hi_prec_clock, p->coef_interp,
      p->max_coefs_size, p->noIOpt, sox_false, sox_false,0);

  if (err)
    return err;

  if (!p->rate.num_stages) {
    lsx_warn("input and output rates too close, skipping resampling");
    return SOX_EFF_NULL;
  }

  if (lsx_dsd_memory_active()) {
    /* The public effect supplies at most one graph-flow block, twice its
     * initial LPC history, or the 1024-word drain batch per stage run. */
    size_t batch=max((size_t)1024,sox_globals.bufsiz/effp->flows);
    if (p->rate.lpc_length>SIZE_MAX/2 ||
        !rate_prepare_pair_scratch(&p->rate,max(batch,2*p->rate.lpc_length))) {
      if (!lsx_dsd_memory_refused()) lsx_dsd_memory_refuse();
      lsx_fail("rate: cannot admit paired stage scratch before flow");
      rate_close_owned(&p->rate,effp->flow==0);
      return SOX_ENOMEM;
    }
  }

  return SOX_SUCCESS;
}

/* Zero-spill pairing (OI-W2-02; owner decision 2026-12-28, option 1).
 * The effect's stages carry (reference, continued) words. The edge
 * extension of the reference words is R15's Vorbis LPC on the consumed
 * history (R15-C); that of the continued words is the tapered predictor.
 * The paired stages copy the reference word wherever no differing word lies
 * within a stage's literal FIR support, so only edge blocks differ from
 * R15-C. iref/oref carry a separate reference input/output (the DSD lane);
 * without them, the reference input is the input itself. */
static int rate_is_paired(rate_t const *rp)
{
  return rp->num_stages && rp->stages[0].paired;
}

/* The pairing changes only edge words. In the interior both streams are
 * equal, and carrying pairs there costs time for nothing. Every word in
 * every FIFO equal (bitwise) means every later output is equal until a
 * differing word enters: the rate effect then runs single words, and
 * returns to pairs (each word duplicated) before one does. */
static int rate_pairs_clean(rate_t * rp)
{
  int i;
  for (i = 0; i <= rp->num_stages; ++i) {
    fifo_t * f = &rp->stages[i].fifo;
    lsx_rate_pair const * w = lsx_fifo_read_ptr(f);
    size_t k, n = lsx_fifo_occupancy(f);
    for (k = 0; k < n; ++k)
      if (memcmp(&w[k].reference, &w[k].continued, sizeof(double))) return 0;
  }
  return 1;
}

static void rate_set_single(rate_t * rp)
{
  int i;
  for (i = 0; i <= rp->num_stages; ++i) {
    fifo_t * f = &rp->stages[i].fifo;
    size_t k, n = lsx_fifo_occupancy(f);
    lsx_rate_pair const * w = (lsx_rate_pair const *)(f->data + f->begin);
    double * d = (double *)(f->data + f->begin);
    for (k = 0; k < n; ++k) {double r = w[k].reference; d[k] = r;} /* in place, forwards */
    f->item_size = sizeof(double);
    f->end = f->begin + n * sizeof(double);
    rp->stages[i].paired = 0;
  }
}

static int rate_set_paired(rate_t * rp)
{
  int i;
  for (i = 0; i <= rp->num_stages; ++i) {
    fifo_t * f = &rp->stages[i].fifo;
    size_t k, n = lsx_fifo_occupancy(f);
    double * tmp = malloc((n ? n : 1) * sizeof(double));
    lsx_rate_pair * w;
    if (!tmp) return 0;
    if (n) memcpy(tmp, f->data + f->begin, n * sizeof(double));
    f->begin = f->end = 0;
    f->item_size = sizeof(lsx_rate_pair);
    w = lsx_fifo_reserve(f, n);
    for (k = 0; k < n; ++k) w[k] = (lsx_rate_pair){tmp[k], tmp[k]};
    free(tmp);
    rp->stages[i].paired = 1;
  }
  return 1;
}

static int rate_scratch(rate_t *rp, size_t n)
{
  if (n <= rp->scratch_cap) return 1;
  {
    double *a = realloc(rp->scratch[0], n * sizeof(double));
    if (!a) return 0;
    rp->scratch[0] = a;
    a = realloc(rp->scratch[1], n * sizeof(double));
    if (!a) return 0;
    rp->scratch[1] = a;
  }
  rp->scratch_cap = n;
  return 1;
}

static int rate_load(rate_t *rp, void *t, sox_sample_t const *ref,
    sox_sample_t const *cont, size_t n)
{
  lsx_rate_pair *w = t;
  size_t i;
  if (!rate_is_paired(rp)) {lsx_load_samples(t, cont, n); return 1;}
  if (!rate_scratch(rp, n)) return 0;
  lsx_load_samples(rp->scratch[0], ref, n);
  lsx_load_samples(rp->scratch[1], cont, n);
  for (i = 0; i < n; ++i)
    w[i] = (lsx_rate_pair){rp->scratch[0][i], rp->scratch[1][i]};
  return 1;
}

static int rate_save(sox_effect_t *effp, rate_t *rp, sox_sample_t *obuf,
    sox_sample_t *oref, void const *s, size_t n)
{
  lsx_rate_pair const *w = s;
  sox_uint64_t ref_clips = 0;
  size_t i;
  if (!n) return 1;
  if (!rate_is_paired(rp)) {
    lsx_save_samples(obuf, s, n, &effp->clips);
    if (oref) lsx_save_samples(oref, s, n, &ref_clips); /* streams agree */
    return 1;
  }
  if (!rate_scratch(rp, n)) return 0;
  for (i = 0; i < n; ++i) {
    rp->scratch[0][i] = w[i].reference;
    rp->scratch[1][i] = w[i].continued;
  }
  lsx_save_samples(obuf, rp->scratch[1], n, &effp->clips);
  if (oref) lsx_save_samples(oref, rp->scratch[0], n, &ref_clips);
  return 1;
}

#define RATE_ITEMS(s, k) ((void const *)((char const *)(s) + (k) * rp->stages[0].fifo.item_size))

static int rate_flow_impl(sox_effect_t * effp, const sox_sample_t * iref,
    const sox_sample_t * ibuf, sox_sample_t * oref, sox_sample_t * obuf,
    size_t * isamp, size_t * osamp)
{
  priv_t * p = (priv_t *)effp->priv;
  rate_t * rp = (rate_t *)&p->rate;
  size_t iavail = *isamp;
  size_t odone = *osamp;
  size_t used = 0; /* input actually consumed by this call */
  void const *s;

  if (!iref) iref = ibuf;
  if (rp->lpc_count < rp->lpc_length) {
    const size_t fill_buffer = (rp->lpc_count + iavail < rp->lpc_length) ? iavail : rp->lpc_length - rp->lpc_count;
    /* initially fill the end to leave room for backwards extrapolation */
    memcpy(rp->lpc_buffer + rp->lpc_length + rp->lpc_count, ibuf, fill_buffer * sizeof(*ibuf));
    if (rp->lpc_ref)
      memcpy(rp->lpc_ref + rp->lpc_length + rp->lpc_count, iref, fill_buffer * sizeof(*iref));
    ibuf += fill_buffer;
    iref += fill_buffer;
    rp->lpc_count += fill_buffer;
    iavail -= fill_buffer;
    used += fill_buffer;
    if (rp->lpc_count == rp->lpc_length) {
      void *t;
      extend_signal_in(rp->lpc_buffer + rp->lpc_length, rp->lpc_length, rp->lpc_length, 1);
      if (rp->lpc_ref)
        extend_signal_in_r15(rp->lpc_ref + rp->lpc_length, rp->lpc_length, rp->lpc_length, 1);
      t = rate_input(rp, NULL, rp->lpc_length * 2);
      if (!rate_load(rp, t, rp->lpc_ref ? rp->lpc_ref : rp->lpc_buffer, rp->lpc_buffer, rp->lpc_length * 2))
        return LSX_EFF_FATAL;
      rate_process(&p->rate);
      if (rate_failed(rp)) return LSX_EFF_FATAL;
      memmove(rp->lpc_buffer, rp->lpc_buffer + rp->lpc_length, rp->lpc_length * sizeof(sox_sample_t));
      if (rp->lpc_ref)
        memmove(rp->lpc_ref, rp->lpc_ref + rp->lpc_length, rp->lpc_length * sizeof(sox_sample_t));
      rp->samples_in -= rp->lpc_length;
    } else {
      *isamp = used;
      *osamp = 0;
      return SOX_SUCCESS;
    }
  }

  if (rp->lpc_trim > 0) {
    size_t skip;

    s = rate_output(&p->rate, NULL, &odone);
    skip = (odone < (size_t)rp->lpc_trim) ? odone : (size_t)rp->lpc_trim;
    rp->lpc_trim -= skip;
    odone -= skip;
    s = RATE_ITEMS(s, skip);
    rp->samples_out -= skip;
    if (odone > 0 && !rate_save(effp, rp, obuf, oref, s, odone)) return LSX_EFF_FATAL;
  } else {
    s = rate_output(&p->rate, NULL, &odone);
    if (!rate_save(effp, rp, obuf, oref, s, odone)) return LSX_EFF_FATAL;
  }

  if (iavail && odone < *osamp) {
    void * t;
    /* Keep the last input samples for end extrapolation. Only input that
     * is consumed here may enter this history: when the output is full the
     * same samples are offered again (isamp = 0), and recording them now
     * would duplicate them and make the end extension depend on buffering. */
    const size_t keep_new_samples = (iavail < (size_t)rp->lpc_length) ? iavail : (size_t)rp->lpc_length;
    if (keep_new_samples < (size_t)rp->lpc_length) {
      memmove(rp->lpc_buffer, rp->lpc_buffer + keep_new_samples, ((size_t)rp->lpc_length - keep_new_samples) * sizeof(sox_sample_t));
      if (rp->lpc_ref)
        memmove(rp->lpc_ref, rp->lpc_ref + keep_new_samples, ((size_t)rp->lpc_length - keep_new_samples) * sizeof(sox_sample_t));
    }
    memcpy(rp->lpc_buffer + (rp->lpc_length - keep_new_samples), (ibuf + iavail - keep_new_samples), keep_new_samples * sizeof(sox_sample_t));
    if (rp->lpc_ref)
      memcpy(rp->lpc_ref + (rp->lpc_length - keep_new_samples), (iref + iavail - keep_new_samples), keep_new_samples * sizeof(sox_sample_t));
    if (rp->lpc_ref && !rate_is_paired(rp) && iref != ibuf &&
        memcmp(iref, ibuf, iavail * sizeof(*ibuf)) && !rate_set_paired(rp))
      return LSX_EFF_FATAL;
    t = rate_input(&p->rate, NULL, iavail);
    if (!rate_load(rp, t, iref, ibuf, iavail)) return LSX_EFF_FATAL;
    rate_process(&p->rate);
    if (rate_failed(rp)) return LSX_EFF_FATAL;
    used += iavail;
    if (rp->lpc_ref && rate_is_paired(rp) && rp->lpc_count == rp->lpc_length &&
        rate_pairs_clean(rp))
      rate_set_single(rp);
  }
  /* Report exactly the consumed input. Samples taken into the start history
   * above are consumed even if the output is now full; reporting 0 for them
   * (as before) made the caller offer them again. */
  *isamp = used;
  *osamp = odone;
  return SOX_SUCCESS;
}

static int flow_rate(sox_effect_t * effp, const sox_sample_t * ibuf,
                sox_sample_t * obuf, size_t * isamp, size_t * osamp)
{
  return rate_flow_impl(effp, NULL, ibuf, NULL, obuf, isamp, osamp);
}

/* A queued prefix may include start-extension words that are not output
 * frames. Bound the read by both pending trim and the legitimate count.
 * This formulation cannot overflow when the two counts are added. */
static size_t drain_read_limit(const rate_t *rp, size_t capacity)
{
  uint64_t owed = rp->samples_out_max > rp->samples_out ?
      (uint64_t)(rp->samples_out_max - rp->samples_out) : 0;
  size_t real = owed < capacity ? (size_t)owed : capacity;
  return real + min(rp->lpc_trim, capacity - real);
}

static int rate_drain_impl(sox_effect_t * effp, sox_sample_t * oref,
    sox_sample_t * obuf, size_t * osamp)
{
  priv_t * p = (priv_t *)effp->priv;
  rate_t * rp = (rate_t *)&p->rate;
  void const *s;
  size_t odone = *osamp;
  size_t oavail = *osamp;
  size_t odone_tot = 0;
  int short_fill = 0; /* the one-time short-input support fill below */
#define RATE_SAVE(N) do { \
    if (!rate_save(effp, rp, obuf, oref, s, (N))) return LSX_EFF_FATAL; \
    obuf += (N); if (oref) oref += (N); \
  } while (0)
  if (rp->lpc_ref && !rate_is_paired(rp) && !rate_set_paired(rp)) return LSX_EFF_FATAL;
  if (!p->drain_started) {
    /* A short input may still reside entirely in the LPC history.  Zero
     * is a legitimate final count, not the sentinel for an unset target. */
    const int64_t real = rp->lpc_count < rp->lpc_length ?
        (int64_t)rp->lpc_count : rp->samples_in;
    rp->samples_out_max = real / rp->factor + .5;
    p->drain_started = sox_true;
  }
  if (rp->samples_out >= rp->samples_out_max || !oavail) {
    *osamp = 0;
    return SOX_SUCCESS;
  }

  if ((rp->lpc_count > 0) && (rp->lpc_count < rp->lpc_length) && (rp->lpc_trim > 0)) { /* not extrapolated yet */
    void *t;
    const int use_samples = lpc_length(rp->lpc_count, rp->lpc_length, rp->lpc_inratio);
    extend_signal_in(rp->lpc_buffer + rp->lpc_length, use_samples, use_samples, 1);
    if (rp->lpc_ref)
      extend_signal_in_r15(rp->lpc_ref + rp->lpc_length, use_samples, use_samples, 1);
    t = rate_input(&p->rate, NULL, use_samples + rp->lpc_count);
    if (!rate_load(rp, t, (rp->lpc_ref ? rp->lpc_ref : rp->lpc_buffer) + (rp->lpc_length - use_samples),
            rp->lpc_buffer + (rp->lpc_length - use_samples), use_samples + rp->lpc_count))
      return LSX_EFF_FATAL;
    rate_process(&p->rate);
    if (rate_failed(rp)) return LSX_EFF_FATAL;
    memmove(rp->lpc_buffer, rp->lpc_buffer + rp->lpc_length, rp->lpc_count * sizeof(sox_sample_t));
    if (rp->lpc_ref)
      memmove(rp->lpc_ref, rp->lpc_ref + rp->lpc_length, rp->lpc_count * sizeof(sox_sample_t));
    rp->samples_in -= use_samples;
    rp->lpc_trim = use_samples / rp->factor + .5;
  }

  do {
    size_t skip;
    /* Progress marker: a pass that changes none of these cannot change them
     * on the next pass either (very short input whose start trim is never
     * reached). Stop instead of looping forever. */
    const size_t done_before = odone_tot;
    const int64_t out_before = rp->samples_out;
    const int64_t in_before = rp->samples_in;
    const size_t trim_before = rp->lpc_trim, count_before = rp->lpc_count;

    if (rp->lpc_trim > 0) { /* extrapolated beginning not trimmed away yet */
      odone = drain_read_limit(rp, oavail);
      s = rate_output(&p->rate, NULL, &odone);
      skip = (odone < (size_t)rp->lpc_trim) ? odone : (size_t)rp->lpc_trim;
      rp->lpc_trim -= skip;
      s = RATE_ITEMS(s, skip);
      odone -= skip;
      rp->samples_out -= skip;
      if (odone > 0) {
        RATE_SAVE(odone);
        oavail -= odone;
        odone_tot += odone;
      }
      if ((odone == 0) && (skip == 0) && (rp->lpc_count == 0)) { /* no samples generated even though everything has been processed - signal flush */
        rate_flush(&p->rate);
        if (rate_failed(rp)) return LSX_EFF_FATAL;
      }
      odone = oavail;
    }

    if (rp->lpc_count > 0) { /* extrapolate the end of the file */
      void *t;
      const int use_samples = lpc_length(rp->lpc_count, rp->lpc_length, rp->lpc_inratio);
      size_t skip;
      extend_signal_out(rp->lpc_buffer + rp->lpc_count, use_samples, use_samples, 1);
      if (rp->lpc_ref)
        extend_signal_out_r15(rp->lpc_ref + rp->lpc_count, use_samples, use_samples, 1);
      t = rate_input(&p->rate, NULL, use_samples);
      if (!rate_load(rp, t, (rp->lpc_ref ? rp->lpc_ref : rp->lpc_buffer) + rp->lpc_count,
              rp->lpc_buffer + rp->lpc_count, use_samples))
        return LSX_EFF_FATAL;
      rp->lpc_count = 0;
      rate_process(&p->rate);
      if (rate_failed(rp)) return LSX_EFF_FATAL;
      odone = drain_read_limit(rp, oavail);
      s = rate_output(&p->rate, NULL, &odone);
      skip = (odone < (size_t)rp->lpc_trim) ? odone : (size_t)rp->lpc_trim;
      rp->lpc_trim -= skip;
      s = RATE_ITEMS(s, skip);
      odone -= skip;
      rp->samples_out -= skip;
      if (odone > 0) {
        RATE_SAVE(odone);
        oavail -= odone;
        odone_tot += odone;
      }
    }

    if (rp->samples_out + (int64_t)oavail > rp->samples_out_max) oavail = (rp->samples_out < rp->samples_out_max) ? (size_t)(rp->samples_out_max - rp->samples_out) : 0;

    if ((rp->lpc_trim == 0) && (oavail > 0)) {
      rate_flush(&p->rate);
      if (rate_failed(rp)) return LSX_EFF_FATAL;
      odone = oavail;
      s = rate_output(&p->rate, NULL, &odone);
      RATE_SAVE(odone);
      oavail -= odone;
      odone_tot += odone;
    }
    if (odone_tot == done_before && rp->samples_out == out_before &&
        rp->samples_in == in_before && rp->lpc_trim == trim_before &&
        rp->lpc_count == count_before) {
      /* A very short input can leave fewer queued outputs than the pending
       * start trim plus the outputs still owed: the flush above sizes itself
       * from samples_in, which an earlier flush has already reset. Once per
       * call, append zero support (not counted as input) until both are
       * covered, then let the loop deliver. */
      const size_t owed = rp->samples_out_max > rp->samples_out ?
          (size_t)(rp->samples_out_max - rp->samples_out) : 0;
      if ((rp->lpc_trim > 0 || owed > 0) && !short_fill) {
        fifo_t * fifo = &rp->stages[rp->num_stages].fifo;
        void * zeros = lsx_calloc(1024, rp->stages[0].fifo.item_size);
        unsigned guard = 0;
        short_fill = 1;
        while ((size_t)lsx_fifo_occupancy(fifo) < owed + rp->lpc_trim && guard++ < 4096) {
          lsx_fifo_write(&rp->stages[0].fifo, 1024, zeros);
          rate_process(rp);
          if (rate_failed(rp)) {free(zeros); return LSX_EFF_FATAL;}
        }
        free(zeros);
        continue;
      }
      break;
    }
  } while (oavail > 0);
#undef RATE_SAVE

  *osamp = odone_tot;
  return SOX_SUCCESS;
}

static int drain_rate(sox_effect_t * effp, sox_sample_t * obuf, size_t * osamp)
{
  return rate_drain_impl(effp, NULL, obuf, osamp);
}

/* DSD zero-spill lane (dsd_lane.c): reference and continued streams. */
int lsx_rate_flow_lane(sox_effect_t * effp, const sox_sample_t * iref,
    const sox_sample_t * ibuf, sox_sample_t * oref, sox_sample_t * obuf,
    size_t * isamp, size_t * osamp)
{
  priv_t * p = (priv_t *)effp->priv;
  if (!p->shared_ptr->paired || !iref || !oref) { /* configured for pairing */
    lsx_fail("rate: lane flow needs a paired rate effect");
    return LSX_EFF_FATAL;
  }
  return rate_flow_impl(effp, iref, ibuf, oref, obuf, isamp, osamp);
}

int lsx_rate_drain_lane(sox_effect_t * effp, sox_sample_t * oref,
    sox_sample_t * obuf, size_t * osamp)
{
  priv_t * p = (priv_t *)effp->priv;
  if (!p->shared_ptr->paired || !oref) {
    lsx_fail("rate: lane drain needs a paired rate effect");
    return LSX_EFF_FATAL;
  }
  return rate_drain_impl(effp, oref, obuf, osamp);
}

static int stop_rate(sox_effect_t * effp)
{
  priv_t * p = (priv_t *) effp->priv;
  rate_close(&p->rate);
  return SOX_SUCCESS;
}

sox_effect_handler_t const * lsx_rate_effect_fn(void)
{
  static const char usage[] =
    "[-q|-l|-m|-h|-v] [override-options] [frequency]";

  static char const * const extra_usage[] = {
"  -Q QUALITY BANDWIDTH REJ dB   TYPICAL USE",
"-q 0 quick      n/a  ~30 @ Fs/4 Playback on ancient hardware",
"-l 1 low        80%     100     Playback on old hardware (default for play)",
"-m 2 medium     95%     100     Audio playback",
"-g 3 generic    95%     100     16-bit",
"-h 4 high       95%     125     20-bit for 16-bit mastering (default for sox)",
"-e 5 extreme    95%     150     24-bit",
"-v 6 very high  95%     175     28-bit for 24-bit mastering",
"-u 7 ultra      95%     200     32-bit",
"OPTION RANGE  TYPICAL  DESCRIPTION",
"-Q n    0-7      4     Set the quality level to one of -[qlmghevu]",
"-i n   -1-2     -1     Force a particular interpolator coefficient",
"-c n   100-     400    Kbytes of coefficients to try to stay below",
"-B n  53-95     91.3   Pass-band % (0dB pt.) to preserve",
"-A n  85-100    100    % bandwidth without aliasing",
"-f                     Set no pass-band roll-off instead of 0.01dB for -Q 0-2",
"-n                     Disable small integer optimizations",
"-t                     Increase irrational ratio accuracy",
"OVERRIDE OPTIONS (only with -m or higher)",
"-M/-I/-L     Phase response = minimum/intermediate/linear(default)",
"-p 0-100     Any phase response (0 = minimum, 25 = intermediate,",
"                                50 = linear, 100 = maximum)",
"-s           Steep filter (band-width = 99%)",
"-b 74-99.7   Any band-width %",
"-a           Allow aliasing above the pass-band",
"-d 15-33     Required bit-accuracy (pass + stop)",
"-R 90-200    Set bit-accuracy to obtain R dB rejection",
    NULL
  };

  static sox_effect_handler_t handler = {
    "rate", usage, SOX_EFF_RATE,
    create_rate, start_rate, flow_rate, drain_rate, stop_rate, NULL,
    sizeof(priv_t), extra_usage, NULL, NULL,
  };

  return &handler;
}

/* P07: private double-domain SRC.  The public rate handler above remains
 * unchanged, including its historical LPC end extension.  Here both ends
 * of the finite intermediate sequence use numeric zero extension. */
struct lsx_rate_f64 {
  rate_t rate;
  rate_shared_t shared;
  /* Lifetime operations serialized by the job owner; DSP only reads coefs.
   * Checkpoints borrow the immutable group pointer, never the count. */
  size_t *shared_refs;
  uint32_t input_hz, output_hz;
  uint64_t accepted, delivered, final_frames;
  /* Scratch identity, not DSP state: only rate_input/rate_process write
   * FIFO storage; rate_output only advances the final FIFO read cursor. */
  uint64_t fifo_epoch;
  uint64_t padding_limit; /* bounded support, private paced encoder */
  uint64_t padding_charge; /* one live zero batch, not the virtual sequence */
  unsigned identity, finishing, done, paced; /* immutable encoder opt-in */
  unsigned legacy_padding; /* only the historical paced encoder */
  sox_dsd_status_t error;
};

/* Backward conservative support bound. Each stage supplies at least
 * gain*(input-loss) complete words, including initial phase, residual and
 * DFT remL/remM. Compose with ceil(inverse gain), a safe integral upper
 * bound, so a one-word final margin covers ceil of the requested ratio.
 * No floating-point clock arithmetic enters this bound. */
static int rate_f64_padding_limit(const rate_t *r,uint64_t *result)
{
  uint64_t need=1;
  for (int i=r->num_stages;i-->0;) {
    const stage_t *s=&r->stages[i];
    uint64_t inv=0,loss=0;
    if (s->fn==dft_stage_fn) {
      const dft_filter_t *f=&s->shared->dft_filter[s->dft_filter_num];
      uint64_t L=(uint64_t)s->L,M=s->step.parts.integer>0?
          (uint64_t)s->step.parts.integer:UINT64_C(1)<<-s->step.parts.integer;
      inv=M/L+(M%L!=0);
      loss=(uint64_t)f->dft_length+M+L+4;
    } else {
      int half=0,rat=0;
      for (size_t j=0;j<array_length(half_firs);++j)
        if (s->fn==half_firs[j].fn) half=1;
      for (size_t j=0;j<array_length(poly_firs);++j)
        if (s->fn==poly_firs[j].interp[0].fn) rat=1;
      uint64_t num=half?2:rat?(uint64_t)s->step.parts.integer:
          s->exact_den?s->exact_num:(uint64_t)s->step.all;
      uint64_t den=half?1:rat?(uint64_t)s->L:
          s->exact_den?s->exact_den:UINT64_C(1)<<32;
      if (!num || !den || s->use_hi_prec_clock) return 0;
      inv=num/den+(num%den!=0);
      if (s->pre_post>UINT64_MAX-inv-2) return 0;
      loss=(uint64_t)s->pre_post+inv+2;
    }
    if (!inv || need>(UINT64_MAX-loss)/inv) return 0;
    need=need*inv+loss;
  }
  if (need>INT64_MAX-128) return 0;
  *result=max(need,UINT64_C(65536));
  return 1;
}

/* Exact ceil(x*n/d) for the legacy stage clocks. Split both operands
 * at d. Their remainders fit 32 bits, so the product fits uint64_t.
 * No floating-point conversion or compiler-specific wide integer. */
static int rate_legacy_ceil_muldiv(uint64_t x,uint64_t n,uint64_t d,uint64_t *out)
{
  uint64_t q,r,whole,tail,product;
  if (!n || !d || d>(UINT64_C(1)<<32)) return 0;
  q=x/d;r=x%d;
  if (q>UINT64_MAX/n) return 0;
  whole=q*n;
  if (r && n/d>UINT64_MAX/r) return 0;
  tail=r*(n/d);
  product=r*(n%d);
  q=product/d+(product%d!=0);
  if (q>UINT64_MAX-tail) return 0;
  tail+=q;
  if (tail>UINT64_MAX-whole) return 0;
  *out=whole+tail;
  return 1;
}

/* Work backwards from the finite target. The support losses are the
 * same conservative losses as the original one-output padding bound.
 * Unlike ceil(inverse gain) per word, the actual inverse ratio is kept
 * for each entire extent. The DFT loss covers the last incomplete
 * transform and both remainder clocks; FIR loss includes lookahead and
 * the initial/final fractional phase. Ignore initial zero preloads:
 * they can only help. If the target is not reached, the paced drain
 * exhausts every available stage before appending the next zero batch.
 */
static int rate_legacy_required_input(const rate_t *r,uint64_t target,uint64_t *out)
{
  uint64_t need=target;
  for (int i=r->num_stages;i-->0;) {
    const stage_t *s=&r->stages[i];
    uint64_t n,d,loss,inv;
    if (s->fn==dft_stage_fn) {
      const dft_filter_t *f=&s->shared->dft_filter[s->dft_filter_num];
      if (s->L<=0 || !s->step.parts.integer ||
          s->step.parts.integer<=-32 || f->dft_length<=0) return 0;
      d=(uint64_t)s->L;
      n=s->step.parts.integer>0?(uint64_t)s->step.parts.integer:
          UINT64_C(1)<<-s->step.parts.integer;
      loss=(uint64_t)f->dft_length+n+d+4;
    } else {
      int half=0,rat=0,poly=0;
      for (size_t j=0;j<array_length(half_firs);++j)
        if (s->fn==half_firs[j].fn) half=1;
      for (size_t j=0;j<array_length(poly_firs);++j)
        for (size_t k=0;k<array_length(poly_firs[j].interp);++k)
          if (s->fn && s->fn==poly_firs[j].interp[k].fn) {
            poly=1;if (!k) rat=1;
          }
      if (s->use_hi_prec_clock || s->exact_den || (!half && !poly)) return 0;
      if (half) {n=2;d=1;}
      else if (rat) {
        if (s->step.parts.integer<=0 || s->L<=0) return 0;
        n=(uint64_t)s->step.parts.integer;d=(uint64_t)s->L;
      } else {
        if (s->step.all<=0 || s->L!=1) return 0;
        n=(uint64_t)s->step.all;d=UINT64_C(1)<<32;
      }
      inv=n/d+(n%d!=0);
      if (s->pre_post>UINT64_MAX-inv-2) return 0;
      loss=(uint64_t)s->pre_post+inv+2;
    }
    if (!rate_legacy_ceil_muldiv(need,n,d,&need) ||
        need>UINT64_MAX-loss) return 0;
    need+=loss;
  }
  *out=need;
  return 1;
}

/* The stored limit is the pre-batch threshold, as before. Report the
 * maximum actual padding, including the full last 128-frame batch, for
 * callers doing finite-job byte accounting. Never shrink the old cap. */
int lsx_rate_f64_legacy_padding(const lsx_rate_f64_t *ctx,uint64_t accepted,
    uint64_t target,uint64_t *frames)
{
  uint64_t need,limit;
  if (!ctx || !frames || !ctx->legacy_padding) return 0;
  if (ctx->identity || !target) {*frames=0;return 1;}
  if (!rate_legacy_required_input(&ctx->rate,target,&need)) return 0;
  limit=max(ctx->padding_limit,need>accepted?need-accepted:0);
  if (limit>UINT64_MAX-128) return 0;
  *frames=(limit/128+1)*128;
  return 1;
}

static void rate_f64_free_context(lsx_rate_f64_t *ctx)
{
  lsx_dsd_memory_release(ctx->padding_charge);
  lsx_dsd_free(ctx);
}

static sox_dsd_status_t rate_f64_create(
    const lsx_rate_f64_config *cfg, lsx_rate_f64_t **out, unsigned paced,
    unsigned exact_encoder_clock,unsigned paired)
{
  lsx_rate_f64_t *ctx;
  int err;
  double bits;
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out = NULL;
  if (!cfg || !cfg->input_hz || !cfg->output_hz ||
      cfg->phase_percent != 50 || cfg->bandwidth_0db_pct != 95. ||
      cfg->rejection_db != 180.)
    return SOX_DSD_BAD_ARGUMENT;
  ctx = lsx_dsd_calloc(1, sizeof(*ctx));
  if (!ctx) return SOX_DSD_NUMERIC_ERROR;
  ctx->paced = paced;
  ctx->shared.paired=paired;
  ctx->legacy_padding=!!paced && !exact_encoder_clock;
  if (ctx->legacy_padding || paired) {
    size_t bytes=128*(paired?sizeof(lsx_rate_pair):sizeof(double));
    if (!lsx_dsd_memory_claim(bytes)) {
      rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
    }
    ctx->padding_charge=bytes;
  }
  ctx->padding_limit=65536;
  ctx->input_hz = cfg->input_hz;
  ctx->output_hz = cfg->output_hz;
  ctx->identity = cfg->input_hz == cfg->output_hz;
  if (!ctx->identity) {
    /* rate_init expects required effective bits, which its own code maps
     * to rejection = (bits+1) * 20 log10(2). -B is 0 dB bandwidth. */
    bits = cfg->rejection_db / (20. * log10(2.)) - 1.;
    err = rate_init(&ctx->rate, &ctx->shared, cfg->input_hz, cfg->output_hz,
        bits, 50., cfg->bandwidth_0db_pct, 100., rolloff_none,
        sox_false, sox_false, -1, 400, sox_false, sox_true, exact_encoder_clock,1);
    if (err || !ctx->rate.num_stages) {
      rate_close(&ctx->rate);
      rate_f64_free_context(ctx);
      return paired && err==SOX_EINVAL?SOX_DSD_UNSUPPORTED:SOX_DSD_NUMERIC_ERROR;
    }
  }
  if (paired && !ctx->identity && lsx_dsd_memory_active() &&
      !rate_prepare_pair_scratch(&ctx->rate,128)) {
    if (!lsx_dsd_memory_refused()) lsx_dsd_memory_refuse();
    rate_close(&ctx->rate);rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
  }
  if (paced && !ctx->identity && !rate_f64_padding_limit(&ctx->rate,&ctx->padding_limit)) {
    rate_close(&ctx->rate);rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
  }
  /* Research candidate. Bind to one admitted ISA at finite-SRC creation;
   * no new public control, no shared mutable selection. */
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
  if (!ctx->identity) {
    unsigned features = lsx_dsd_features_host();
    unsigned tier = (features & LSX_DSD_CPU_AVX2) ? 4 : 0;
    for (int i = 0; i < ctx->rate.num_stages; ++i)
      if (ctx->rate.stages[i].fn == dft_stage_fn)
        ctx->rate.stages[i].ordered_fft_tier = tier;
    lsx_debug("R7 ordered finite FFT tier=%u", tier);
  }
#endif
  if (paced && !ctx->identity) {
    ctx->shared_refs=lsx_dsd_malloc(sizeof(*ctx->shared_refs));
    if (!ctx->shared_refs) {rate_close(&ctx->rate);rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;}
    *ctx->shared_refs=1;
  }
  *out = ctx;
  return SOX_DSD_OK;
}

sox_dsd_status_t lsx_rate_f64_create(
    const lsx_rate_f64_config *cfg, lsx_rate_f64_t **out)
{
  return rate_f64_create(cfg, out, 0, 0,0);
}

/* The decoder's leading continuation is a whole number of output frames,
 * but shifting an overlap-save FFT by that many frames changes its rounding
 * everywhere. Pad each DFT stage independently until the real input origin
 * lies on its original block/decimation grid. Discard only the corresponding
 * synthetic output prefix, before the next stage sees it. The predictor's
 * actual continuation length, reconstruction and public clocks do not change.
 * This is a pristine, unpaced decoder operation; no encoder clock changes. */
sox_dsd_status_t lsx_rate_f64_align_decode_prefix(lsx_rate_f64_t *ctx,
    uint64_t prefix)
{
  if (!ctx || ctx->paced || ctx->accepted || ctx->delivered || ctx->finishing)
    return SOX_DSD_BAD_ARGUMENT;
  if (ctx->identity) return SOX_DSD_OK;
  for (int i = 0; i < ctx->rate.num_stages; ++i) {
    stage_t *s = &ctx->rate.stages[i];
    uint64_t L = 1, M = 2;
    if (s->fn == dft_stage_fn) {
      const dft_filter_t *f = &s->shared->dft_filter[s->dft_filter_num];
      const uint64_t hop = (uint64_t)(f->dft_length - f->num_taps + 1);
      uint64_t a, b, period, pad, drop;
      L = (uint64_t)s->L;
      M = s->step.parts.integer > 0 ? (uint64_t)s->step.parts.integer :
          UINT64_C(1) << -s->step.parts.integer;
      /* The DFT grid repeats once the upsampled shift is both an integral
       * hop and an integral decimation period. */
      a = hop / rate_gcd64(hop, L);
      b = M / rate_gcd64(M, L);
      if (a > UINT64_MAX / (b / rate_gcd64(a, b))) return SOX_DSD_NUMERIC_ERROR;
      period = a * (b / rate_gcd64(a, b));
      pad = (period - prefix % period) % period;
      if (pad > SIZE_MAX / s->fifo.item_size || pad > UINT64_MAX / L ||
          (pad * L) % M) return SOX_DSD_NUMERIC_ERROR;
      drop = pad * L / M;
      if (drop > SIZE_MAX) return SOX_DSD_NUMERIC_ERROR;
      if (pad) {
        void *zeros;
        if (!lsx_fifo_reserve_checked(&s->fifo, (size_t)pad, &zeros))
          return SOX_DSD_NUMERIC_ERROR;
        memset(zeros, 0, (size_t)pad * s->fifo.item_size);
        s->edge_discard = (size_t)drop;
      }
      lsx_debug("decode prefix=%" PRIu64 " DFT hop=%" PRIu64
          " pad=%" PRIu64 " discard=%" PRIu64, prefix, hop, pad, drop);
    } else {
      int half = 0, rational = 0;
      for (size_t j = 0; j < array_length(half_firs); ++j)
        if (s->fn == half_firs[j].fn) half = 1;
      for (size_t j = 0; j < array_length(poly_firs); ++j)
        if (s->fn == poly_firs[j].interp[0].fn) rational = 1;
      if (!half) {
        if (!rational || s->use_hi_prec_clock) return SOX_DSD_NUMERIC_ERROR;
        L = (uint64_t)s->L;
        M = (uint64_t)s->step.parts.integer;
      }
    }
    if (!L || !M || prefix > UINT64_MAX / L || (prefix * L) % M)
      return SOX_DSD_NUMERIC_ERROR;
    prefix = prefix * L / M;
    if (ctx->shared.paired) {
      if (prefix > SIZE_MAX) return SOX_DSD_NUMERIC_ERROR;
      s->ref_zero = (size_t)prefix;
    }
  }
  /* Decoder grid alignment can increase initial occupancy. Include that
   * actual prefix in the same bound before the context is used. */
  if (ctx->shared.paired && lsx_dsd_memory_active() &&
      !rate_prepare_pair_scratch(&ctx->rate,128)) {
    if (!lsx_dsd_memory_refused()) lsx_dsd_memory_refuse();
    return SOX_DSD_NUMERIC_ERROR;
  }
  return SOX_DSD_OK;
}

sox_dsd_status_t lsx_rate_f64_create_paced(
    const lsx_rate_f64_config *cfg, lsx_rate_f64_t **out)
{
  return rate_f64_create(cfg, out, 1, 1,0);
}

/* Legacy effect pacing changes scheduling only. Keep the historical
 * interpolated clock, rather than silently opting in to strict64 math. */
sox_dsd_status_t lsx_rate_f64_create_legacy_effect(
    const lsx_rate_f64_config *cfg, lsx_rate_f64_t **out)
{
  return rate_f64_create(cfg, out, 1, 0,0);
}

/* Paired decoder SRC: the unpaced decoder scheduler with pair words. */
sox_dsd_status_t lsx_rate_f64_create_decoder_pair(const lsx_rate_f64_config *cfg,
    lsx_rate_f64_t **out)
{
  return rate_f64_create(cfg,out,0,0,1);
}

sox_dsd_status_t lsx_rate_f64_create_pair(const lsx_rate_f64_config *cfg,
    unsigned exact_encoder_clock,lsx_rate_f64_t **out)
{
  if (exact_encoder_clock>1) return SOX_DSD_BAD_ARGUMENT;
  return rate_f64_create(cfg,out,1,exact_encoder_clock,1);
}

/* Only the serialized job initializer may clone a pristine paced SRC.
 * The coefficient allocations are immutable; each sibling owns its stage
 * metadata and zero-history FIFO allocations. No global coefficient cache. */
sox_dsd_status_t lsx_rate_f64_clone_pristine(const lsx_rate_f64_t *donor,
    lsx_rate_f64_t **out)
{
  lsx_rate_f64_t *ctx;
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out=NULL;
  if (!donor || !donor->paced || donor->accepted || donor->delivered ||
      donor->fifo_epoch || donor->finishing || donor->done || donor->error ||
      (!donor->identity && (!donor->shared_refs || *donor->shared_refs==SIZE_MAX)))
    return SOX_DSD_BAD_ARGUMENT;
  ctx=lsx_dsd_malloc(sizeof(*ctx));
  if (!ctx) return SOX_DSD_NUMERIC_ERROR;
  *ctx=*donor;
  ctx->padding_charge=0;
  if (donor->padding_charge) {
    if (!lsx_dsd_memory_claim(donor->padding_charge)) {
      rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
    }
    ctx->padding_charge=donor->padding_charge;
  }
  if (!ctx->identity) {
    size_t count=(size_t)donor->rate.num_stages+1;
    ctx->rate.stages=lsx_dsd_calloc(count,sizeof(*ctx->rate.stages));
    if (!ctx->rate.stages) {rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;}
    for (size_t i=0;i<count;++i) {
      stage_t *s=&ctx->rate.stages[i];
      void *initial;
      *s=donor->rate.stages[i];
      s->shared=s->shared?&ctx->shared:NULL;
      s->pair_work=NULL; /* never share scratch with the donor */
      memset(&s->fifo,0,sizeof(s->fifo));
      if (i+1<count && ctx->shared.paired && !(s->pair_work=pair_work_create(s))) {
        rate_close_owned(&ctx->rate,0);rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
      }
      if (s->pair_work) s->pair_work->checked=s->checked;
      lsx_fifo_create(&s->fifo,donor->rate.stages[i].fifo.item_size);
      if (!lsx_fifo_reserve_checked(&s->fifo,s->preload,&initial)) {
        rate_close_owned(&ctx->rate,0);rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
      }
      if (s->preload) memset(initial,0,s->preload*s->fifo.item_size);
    }
    if (ctx->shared.paired && lsx_dsd_memory_active() &&
        !rate_prepare_pair_scratch(&ctx->rate,128)) {
      if (!lsx_dsd_memory_refused()) lsx_dsd_memory_refuse();
      rate_close_owned(&ctx->rate,0);rate_f64_free_context(ctx);return SOX_DSD_NUMERIC_ERROR;
    }
    ++*ctx->shared_refs;
  }
  *out=ctx;
  return SOX_DSD_OK;
}

/* Extreme upsampling can turn one upstream DFT block into dozens of
 * downstream blocks. Run the final DFT on demand, one block at a time.
 * Ordinary ratios and the unpaced path retain the original scheduler. */
static int rate_f64_deferred_final(const lsx_rate_f64_t *ctx)
{
  return ctx->paced && !ctx->identity &&
      (uint64_t)ctx->output_hz>UINT64_C(64)*ctx->input_hz &&
      ctx->rate.stages[ctx->rate.num_stages-1].fn==dft_stage_fn;
}

static void rate_f64_run(lsx_rate_f64_t *ctx)
{
  int count=ctx->rate.num_stages-rate_f64_deferred_final(ctx);
  for (int i=0;i<count;++i) {
    stage_t *s=&ctx->rate.stages[i];
    rate_stage_run(s,SIZE_MAX);
    if (s->failed) {ctx->error=SOX_DSD_NUMERIC_ERROR;return;}
  }
}

static int rate_f64_input(lsx_rate_f64_t *ctx,const void *in,size_t n)
{
  void *out;
  if (!lsx_fifo_reserve_checked(&ctx->rate.stages[0].fifo,n,&out)) {
    ctx->error=SOX_DSD_NUMERIC_ERROR;return 0;
  }
  if (n) memcpy(out,in,n*ctx->rate.stages[0].fifo.item_size);
  ctx->rate.samples_in+=(int64_t)n;
  return 1;
}

static size_t lsx_rate_f64_available(lsx_rate_f64_t *ctx, void *output,
    size_t limit, uint64_t allowed)
{
  size_t n;
  if (ctx->delivered >= allowed || !limit) return 0;
  n = (size_t)min((uint64_t)limit, allowed - ctx->delivered);
  if (ctx->identity) return 0;
  /* An unprimed SRC has no final FIFO storage. Avoid the zero-length
   * read: its null source is not a valid memcpy argument even for n=0. */
  if (!lsx_fifo_occupancy(&ctx->rate.stages[ctx->rate.num_stages].fifo)) {
    if (!rate_f64_deferred_final(ctx)) return 0;
    stage_t *last=&ctx->rate.stages[ctx->rate.num_stages-1];
    if (ctx->fifo_epoch!=UINT64_MAX) ++ctx->fifo_epoch;
    rate_stage_run(last,1);
    if (last->failed) {ctx->error=SOX_DSD_NUMERIC_ERROR;return 0;}
    if (!lsx_fifo_occupancy(&(last+1)->fifo)) return 0;
  }
  /* The finite path counts delivered frames in uint64_t.  Do not update
   * the legacy signed samples_out counter: a valid finite count can
   * exceed INT64_MAX, and no finite operation uses that legacy counter.
   * The allowed bound above also prevents delivered from wrapping. */
  {
    fifo_t *fifo = &ctx->rate.stages[ctx->rate.num_stages].fifo;
    n = min(n, lsx_fifo_occupancy(fifo));
    lsx_fifo_read(fifo, n, output);
  }
  ctx->delivered += n;
  return n;
}

static sox_dsd_status_t rate_f64_process(lsx_rate_f64_t *ctx,
    const void *input, size_t *input_frames, void *output, size_t *output_frames, unsigned paired)
{
  size_t avail, cap, used = 0, produced = 0;
  uint64_t allowed;
  if (!ctx || ctx->shared.paired!=paired) return SOX_DSD_BAD_ARGUMENT;
  const size_t width=paired?sizeof(lsx_rate_pair):sizeof(double);
  if (!input_frames || !output_frames) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  avail = *input_frames;
  cap = *output_frames;
  *input_frames = *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->finishing) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  if ((!input && avail) || !output ||
      avail > SIZE_MAX / width || cap > SIZE_MAX / width)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (ctx->accepted > UINT64_MAX - avail)
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  if (ctx->identity) {
    produced = min(avail, cap);
    if (produced) memcpy(output, input, produced * width);
    ctx->accepted += produced;
    ctx->delivered += produced;
    *input_frames = *output_frames = produced;
    return produced < avail ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
  }
  while (produced < cap) {
    if (!lsx_dsd_count_convert(ctx->accepted, ctx->input_hz,
                               ctx->output_hz, &allowed))
      return ctx->error = SOX_DSD_NUMERIC_ERROR;
    size_t got=lsx_rate_f64_available(ctx,(char *)output+produced*width,
                                       cap - produced, allowed);
    if (ctx->error) return ctx->error;
    produced += got;
    if (got && rate_f64_deferred_final(ctx)) continue;
    /* Encoder callers can retain unconsumed input. Do not grow a queue
     * after exhausting their output capacity. Decoder and legacy callers
     * retain the original commitment contract. */
    if (ctx->paced && produced == cap) break;
    if (used == avail) break;
    /* A bounded batch limits intermediate queues and keeps calls independent
     * of caller chunk size.  Only committed input contributes to the
     * conservative pre-EOF output-count holdback. */
    {
      size_t take = min(avail - used, (size_t)128);
      if (ctx->rate.samples_in > INT64_MAX - (int64_t)take)
        return ctx->error = SOX_DSD_NUMERIC_ERROR;
      if (ctx->fifo_epoch!=UINT64_MAX) ++ctx->fifo_epoch;
      if (!rate_f64_input(ctx,(const char *)input+used*width,take)) return ctx->error;
      ctx->accepted += take;
      used += take;
      rate_f64_run(ctx);
      if (ctx->error) return ctx->error;
    }
  }
  *input_frames = used;
  *output_frames = produced;
  return used < avail ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
}

static sox_dsd_status_t rate_f64_finish(lsx_rate_f64_t *ctx,
    uint64_t final_frames, void *output, size_t *output_frames,unsigned paired)
{
  size_t cap, produced = 0;
  if (!ctx || ctx->shared.paired!=paired) return SOX_DSD_BAD_ARGUMENT;
  const size_t width=paired?sizeof(lsx_rate_pair):sizeof(double);
  if (!output_frames) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  cap = *output_frames;
  *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->done) return SOX_DSD_DONE;
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  if (!output || cap > SIZE_MAX / width)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (ctx->finishing && ctx->final_frames != final_frames)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (!ctx->finishing && ctx->legacy_padding && !ctx->identity &&
      ctx->delivered<final_frames) {
    uint64_t frames;
    /* If the conservative arithmetic cannot represent the full bound,
     * keep the original cap; an already sufficient finish must still
     * succeed. A later crossing is a checked permanent error, not a
     * wrapped count or an unbounded padding loop. */
    if (lsx_rate_f64_legacy_padding(ctx,ctx->accepted,final_frames,&frames) && frames)
      ctx->padding_limit=frames-128;
  }
  ctx->finishing = 1;
  ctx->final_frames = final_frames;
  if (ctx->identity || ctx->delivered >= final_frames) {
    ctx->done = 1;  /* caller's shorter finite native timebase wins */
    return SOX_DSD_DONE;
  }
  while (produced < cap && ctx->delivered < final_frames) {
    size_t got = lsx_rate_f64_available(ctx,(char *)output+produced*width,
                                        cap - produced, final_frames);
    if (ctx->error) return ctx->error;
    produced += got;
    if (got) continue;
    /* No LPC; append numeric zeros until the backend's centered filters
     * have enough lookahead.  Bound support work to prevent a silent loop. */
    if (ctx->rate.samples_in > INT64_MAX - 128 ||
        (uint64_t)(ctx->rate.samples_in - (int64_t)ctx->accepted) > ctx->padding_limit)
      return ctx->error = SOX_DSD_NUMERIC_ERROR;
    {
      if (ctx->fifo_epoch!=UINT64_MAX) ++ctx->fifo_epoch;
      if (paired) {
        lsx_rate_pair zeros[128]={0};
        if (!rate_f64_input(ctx,zeros,128)) return ctx->error;
      } else {
        double zeros[128]={0};
        if (!rate_f64_input(ctx,zeros,128)) return ctx->error;
      }
      rate_f64_run(ctx);
      if (ctx->error) return ctx->error;
    }
  }
  *output_frames = produced;
  if (ctx->delivered == final_frames) {
    ctx->done = 1;
    return SOX_DSD_DONE;
  }
  return SOX_DSD_NEED_OUTPUT;
}

sox_dsd_status_t lsx_rate_f64_process(lsx_rate_f64_t *ctx,const double *input,
    size_t *ni,double *output,size_t *no)
{return rate_f64_process(ctx,input,ni,output,no,0);}
sox_dsd_status_t lsx_rate_f64_finish(lsx_rate_f64_t *ctx,uint64_t n,double *output,size_t *no)
{return rate_f64_finish(ctx,n,output,no,0);}
sox_dsd_status_t lsx_rate_f64_process_pair(lsx_rate_f64_t *ctx,const lsx_rate_pair *input,
    size_t *ni,lsx_rate_pair *output,size_t *no)
{return rate_f64_process(ctx,input,ni,output,no,1);}
sox_dsd_status_t lsx_rate_f64_finish_pair(lsx_rate_f64_t *ctx,uint64_t n,lsx_rate_pair *output,size_t *no)
{return rate_f64_finish(ctx,n,output,no,1);}

/* A channel step is speculative until the coordinator has checked every
 * earlier channel. Save live FIFO bytes, not filter coefficients or unused
 * allocation contents. Restore by exchanging storage so the failure path
 * needs no allocation, even if processing emptied or grew a FIFO. */
struct lsx_rate_f64_checkpoint {
  const lsx_rate_f64_t *owner;
  lsx_rate_f64_t saved;
  stage_t *stages;
  size_t count;
  /* A shared snapshot borrows only the bytes, never stage metadata.
   * All members of an ordered batch stay alive until the batch ends. */
  struct lsx_rate_f64_checkpoint *anchor;
  uint64_t stamp, anchor_stamp;
  int valid;
};

void lsx_rate_f64_checkpoint_destroy(lsx_rate_f64_checkpoint *b)
{
  size_t i;
  if (!b) return;
  for (i=0;i<b->count;++i) {
    free(b->stages[i].fifo.data);
    lsx_dsd_memory_release(b->stages[i].fifo.allocation);
  }
  lsx_dsd_free(b->stages);
  lsx_dsd_free(b);
}

static lsx_rate_f64_checkpoint *rate_f64_anchor(const lsx_rate_f64_t *ctx,
    const lsx_rate_f64_checkpoint *b,const lsx_rate_f64_checkpoint *previous,size_t count)
{
  lsx_rate_f64_checkpoint *anchor=NULL;
  size_t i;
  if (previous && previous!=b && previous->valid && previous->owner==ctx &&
      previous->count==count && ctx->fifo_epoch!=UINT64_MAX &&
      previous->saved.fifo_epoch==ctx->fifo_epoch) {
    lsx_rate_f64_checkpoint *a=previous->anchor;
    if (a && a!=b && a->valid && a->anchor==a && a->owner==ctx &&
        a->count==count && a->stamp!=UINT64_MAX &&
        a->stamp==previous->anchor_stamp &&
        a->saved.fifo_epoch==ctx->fifo_epoch) {
      /* Same write epoch; every active interval must be a subset of the
       * copied interval. Reading can advance begin, but cannot alter bytes. */
      for (i=0;i<count;++i) {
        const fifo_t *live=&ctx->rate.stages[i].fifo, *saved=&a->stages[i].fifo;
        if (live->item_size!=saved->item_size || live->end!=saved->end ||
            live->begin<saved->begin || live->begin>live->end) break;
      }
      if (i==count) anchor=a;
    }
  }
  return anchor;
}

/* Requested allocation footprint after a successful save (not allocator
 * peak RSS or realloc's internal temporary). The producer owns both inputs;
 * the exact same alias predicate is used by rate_f64_save below. */
size_t lsx_rate_f64_checkpoint_required(const lsx_rate_f64_t *ctx,
    const lsx_rate_f64_checkpoint *b,const lsx_rate_f64_checkpoint *previous)
{
  size_t i,count,n;
  const lsx_rate_f64_checkpoint *anchor;
  if (!ctx || ctx->rate.lpc_buffer) return SIZE_MAX;
  count=ctx->identity?0:(size_t)ctx->rate.num_stages+1;
  if ((b && (b->owner!=ctx || b->count!=count)) ||
      count>(SIZE_MAX-sizeof(*b))/sizeof(*b->stages)) return SIZE_MAX;
  anchor=rate_f64_anchor(ctx,b,previous,count);
  n=sizeof(*b)+count*sizeof(*b->stages);
  for (i=0;i<count;++i) {
    size_t allocation=b?b->stages[i].fifo.allocation:0;
    if (!anchor && ctx->rate.stages[i].fifo.end>allocation)
      allocation=ctx->rate.stages[i].fifo.end;
    if (allocation>SIZE_MAX-n) return SIZE_MAX;
    n+=allocation;
  }
  return n;
}

/* Only the ordered batch API may borrow from the immediately previous
 * successful save. A restore consumes the group (no second restoration
 * from an alias); all slots remain allocated until the batch is discarded.
 * Mutation epochs saturate rather than wrap. Stamps prevent stale aliases
 * from silently referring to a reused anchor. */
static int rate_f64_save(const lsx_rate_f64_t *ctx, lsx_rate_f64_checkpoint **out,
    const lsx_rate_f64_checkpoint *previous)
{
  lsx_rate_f64_checkpoint *b, *anchor=NULL;
  size_t i, count;
  if (!ctx || !out) return 0;
  /* The private finite SRC never enables the legacy LPC extension. */
  if (ctx->rate.lpc_buffer) return 0;
  count=ctx->identity?0:(size_t)ctx->rate.num_stages+1;
  b=*out;
  if (!b) {
    b=lsx_dsd_calloc(1,sizeof(*b));
    if (!b) return 0;
    if (count) {
      b->stages=lsx_dsd_calloc(count,sizeof(*b->stages));
      if (!b->stages) {lsx_dsd_free(b);return 0;}
    }
    b->owner=ctx;b->count=count;*out=b;
  }
  b->valid=0;
  if (b->owner!=ctx || b->count!=count) return 0;
  if (b->stamp!=UINT64_MAX) ++b->stamp;
  anchor=rate_f64_anchor(ctx,b,previous,count);
  for (i=0;i<count;++i) {
    const stage_t *src=&ctx->rate.stages[i];
    stage_t *dst=&b->stages[i];
    char *data=dst->fifo.data;
    size_t allocation=dst->fifo.allocation;
    if (!anchor && src->fifo.end>allocation) {
      char *fresh;
      if (!lsx_dsd_memory_claim(src->fifo.end)) return 0;
      fresh=realloc(data,src->fifo.end);
      if (!fresh) {lsx_dsd_memory_release(src->fifo.end);return 0;}
      lsx_dsd_memory_release(allocation);
      data=fresh;allocation=src->fifo.end;
    }
    *dst=*src;
    dst->fifo.data=data;dst->fifo.allocation=allocation;
    if (!anchor && src->fifo.end>src->fifo.begin)
      memcpy(data+src->fifo.begin,src->fifo.data+src->fifo.begin,
          src->fifo.end-src->fifo.begin);
  }
  b->anchor=anchor?anchor:b;
  b->anchor_stamp=b->anchor->stamp;
  b->saved=*ctx;b->valid=1;
  return 1;
}

int lsx_rate_f64_save(const lsx_rate_f64_t *ctx, lsx_rate_f64_checkpoint **out)
{return rate_f64_save(ctx,out,NULL);}

int lsx_rate_f64_save_after(const lsx_rate_f64_t *ctx,
    lsx_rate_f64_checkpoint **out,const lsx_rate_f64_checkpoint *previous)
{return rate_f64_save(ctx,out,previous);}

int lsx_rate_f64_restore_ready(const lsx_rate_f64_t *ctx,
    const lsx_rate_f64_checkpoint *b)
{
  const lsx_rate_f64_checkpoint *a;
  return ctx && b && b->valid && b->owner==ctx && (a=b->anchor) &&
      a->valid && a->owner==ctx && a->anchor==a && a->stamp==b->anchor_stamp;
}

/* Report actual allocation footprint, not just live bytes. All caller-owned
 * slots, including a retired anchor still referenced by the producer, count. */
size_t lsx_rate_f64_checkpoint_bytes(const lsx_rate_f64_checkpoint *b)
{
  size_t i, n;
  if (!b) return 0;
  n=sizeof(*b)+b->count*sizeof(*b->stages);
  for (i=0;i<b->count;++i) {
    if (b->stages[i].fifo.allocation>SIZE_MAX-n) return SIZE_MAX;
    n+=b->stages[i].fifo.allocation;
  }
  return n;
}

/* Bytes copied by the last successful save: stage metadata and live FIFO
 * intervals only. Allocation footprint is reported separately. */
size_t lsx_rate_f64_checkpoint_copied(const lsx_rate_f64_checkpoint *b)
{
  size_t i,n;
  if (!b || !b->valid) return 0;
  n=sizeof(b->saved)+b->count*sizeof(*b->stages);
  if (b->anchor==b) for (i=0;i<b->count;++i) {
    size_t live=b->stages[i].fifo.end-b->stages[i].fifo.begin;
    if (live>SIZE_MAX-n) return SIZE_MAX;
    n+=live;
  }
  return n;
}

void lsx_rate_f64_restore(lsx_rate_f64_t *ctx, lsx_rate_f64_checkpoint *b)
{
  size_t i;
  uint64_t epoch=ctx->fifo_epoch;
  lsx_rate_f64_checkpoint *anchor;
  assert(b && b->valid && b->owner==ctx);
  anchor=b->anchor;
  assert(anchor && anchor->valid && anchor->owner==ctx && anchor->anchor==anchor &&
      anchor->stamp==b->anchor_stamp);
  *ctx=b->saved; /* The stages array and immutable coefficients never move. */
  /* Never reuse a write epoch across a restored/branched trajectory. */
  ctx->fifo_epoch=epoch==UINT64_MAX?epoch:epoch+1;
  for (i=0;i<b->count;++i) {
    stage_t *dst=&ctx->rate.stages[i], *src=&b->stages[i];
    fifo_t *storage=&anchor->stages[i].fifo;
    fifo_t discarded=dst->fifo;
    *dst=*src;
    dst->fifo.data=storage->data;dst->fifo.allocation=storage->allocation;
    /* Only the anchor owns the borrowed bytes. Exchange allocations; do
     * not change any other slot's independently owned reusable storage. */
    *storage=discarded;
  }
  anchor->valid=0;b->valid=0;
}

void lsx_rate_f64_destroy(lsx_rate_f64_t *ctx)
{
  if (!ctx) return;
  if (!ctx->identity) {
    int last=!ctx->shared_refs || --*ctx->shared_refs==0;
    rate_close_owned(&ctx->rate,last);
    if (last) lsx_dsd_free(ctx->shared_refs);
  }
  rate_f64_free_context(ctx);
}
