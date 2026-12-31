/* Long-span cascade of factor-two FIR stages (see dsd_cascade.h). */
#include "sox_i.h"
#include "dsd_cascade.h"
#include "dsd_kernels.h"
#include "dsd_fir_batch.h"
#include <stdlib.h>
#include <string.h>

#define ROW 8u
#define HALF_TAPS 57u
#define FRONT 64u /* decision rows before a segment; HALF_TAPS - 1 are used */

int lsx_dsd_cascade_select(const double *half)
{
#ifdef SDM_LANES_X86
  const unsigned host=lsx_dsd_features_host();
  const unsigned two=LSX_DSD_CPU_SSE2|LSX_DSD_CPU_AVX1|LSX_DSD_CPU_AVX2;
  const unsigned five=two|LSX_DSD_CPU_AVX512F|LSX_DSD_CPU_AVX512VL;
  const char *limit=getenv("SOX_DSD_CASCADE");
  int tier=(host&five)==five?3:(host&two)==two?2:0;
  unsigned i;
  if (limit && *limit && strcmp(limit,"avx512")) {
    if (strcmp(limit,"avx2")) return 0;
    if (tier>2) tier=2;
  }
  /* What the first stage's kernel relies on. */
  for (i=0;i<14;++i) if (!(i&1?half[2*i+1]>0:half[2*i+1]<0)) return 0;
  return half[28]>0?tier:0;
#else
  (void)half;
  return 0;
#endif
}

size_t lsx_dsd_cascade_unit(const lsx_dsd_cascade_plan *p)
{
  /* Every segment of a half-band stage is at least its history long, and a
   * segment is whole bytes with a multiple of four outputs. */
  const size_t unit=(size_t)ROW*64u<<(p->stages>1?p->stages-2:0);
  return max(unit,(size_t)ROW*64u);
}

static size_t history(const lsx_dsd_cascade_plan *p,unsigned j) {return p->stage[j].taps-1;}

/* Rows of the widest input buffer of the stages after the first. */
static size_t buffer_rows(const lsx_dsd_cascade_plan *p)
{
  return LSX_DSD_CASCADE_SPAN/ROW/2+max(history(p,p->stages-1),(size_t)HALF_TAPS-1);
}

size_t lsx_dsd_cascade_work(const lsx_dsd_cascade_plan *p)
{
  const size_t decisions=(FRONT+LSX_DSD_CASCADE_SPAN/ROW+7)/8; /* bytes, in doubles */
  const size_t rows=LSX_DSD_CASCADE_ROWS+HALF_TAPS;
  return 2*ROW*buffer_rows(p)+((decisions+7)&~(size_t)7)+ROW*rows;
}

#ifdef SDM_LANES_X86
/* Byte t of d: decision t - FRONT of each segment, segment l in bit l. */
static void transpose(const uint64_t *words,size_t seg,uint8_t *d)
{
  const uint8_t *from=(const uint8_t *)words-FRONT/8;
  const size_t bytes=(FRONT+seg)/8;
  size_t i;unsigned l;
  for (i=0;i<bytes;++i) {
    uint64_t x=0,t;
    for (l=0;l<8;++l) x|=(uint64_t)from[l*seg/8+i]<<(8*l);
    t=(x^(x>>7))&UINT64_C(0x00AA00AA00AA00AA);x^=t^(t<<7);
    t=(x^(x>>14))&UINT64_C(0x0000CCCC0000CCCC);x^=t^(t<<14);
    t=(x^(x>>28))&UINT64_C(0x00000000F0F0F0F0);x^=t^(t<<28);
    memcpy(d+8*i,&x,8);
  }
}

/* Consecutive samples, m per segment, from rows. */
static void unroll(const double *rows,size_t m,double *out)
{
  size_t k;unsigned l;
  for (l=0;l<ROW;++l) for (k=0;k<m;++k) out[l*m+k]=rows[ROW*k+l];
}

void lsx_dsd_cascade_run(const lsx_dsd_cascade_plan *p,double *const *hist,
    const uint64_t *words,size_t n,double *out,double *work)
{
  const lsx_dsd_cascade_kernels *f=p->tier==3?&lsx_dsd_cascade_avx512:&lsx_dsd_cascade_avx2;
  const size_t rows=buffer_rows(p);
  double *a=work,*b=a+ROW*rows,*expand=b+ROW*rows,*to;
  uint8_t *d=(uint8_t *)(expand+ROW*(LSX_DSD_CASCADE_ROWS+HALF_TAPS));
  size_t seg=n/ROW,H=p->stages>1?history(p,1):0; /* per segment: inputs of stage j */
  unsigned j;
  transpose(words,seg,d);
  seg/=2;
  f->bits(p->stage[0].h,d+FRONT-(HALF_TAPS-1)+p->stage[0].first,seg,a+ROW*H,expand);
  for (j=1;j<p->stages;++j) {
    /* a: H rows for the history, then seg rows of new inputs */
    const size_t next=j+1<p->stages?history(p,j+1):0;
    const int last=j+1==p->stages;
    size_t r;unsigned l;
    if (last && seg<H) break;
    for (r=0;r<H;++r) {
      const double *from=a+ROW*(seg+r);
      a[ROW*r]=hist[j][r];
      for (l=1;l<ROW;++l) a[ROW*r+l]=from[l-1];
    }
    for (r=0;r<H;++r) hist[j][r]=a[ROW*(seg+r)+ROW-1];
    seg/=2;
    if (last) {
      f->last(p->stage[j].h,p->stage[j].taps,p->sums,a+ROW*p->stage[j].first,seg,b);
      unroll(b,seg,out);
      return;
    }
    f->half(p->stage[j].h,a+ROW*p->stage[j].first,seg,b+ROW*next);
    to=a;a=b;b=to;H=next;
  }
  if (j==p->stages) {unroll(a,seg,out);return;}
  {
    /* The last bank on consecutive inputs: b is large enough, because m is
     * less than ROW * H here. */
    const size_t m=seg*ROW,first=p->stage[j].first,total=H+m-first;
    double *line=b,*even=line+((H+m+7)&~(size_t)7),*odd=even+((total/2+8)&~(size_t)7);
    size_t i;
    memcpy(line,hist[j],H*sizeof(*line));
    unroll(a+ROW*H,seg,line+H);
    memcpy(hist[j],line+m,H*sizeof(*line));
    for (i=0;2*i+1<total;++i) {even[i]=line[first+2*i];odd[i]=line[first+2*i+1];}
    if (total&1) even[i]=line[first+2*i];
    i=f->line(p->stage[j].h,p->stage[j].taps,p->sums,even,odd,m/2,out);
    for (;i<m/2;++i) out[i]=p->single(p->stage[j].h,p->stage[j].taps,line+first+2*i,0);
  }
}
#endif
