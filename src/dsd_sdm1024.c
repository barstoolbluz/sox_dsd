/* R6 frozen tree-sum controller with R10 isolated native kernels. Dispatch once per stream. */
#include "dsd_sdm1024.h"
#include "dsd_kernels.h"
#include "pcm_f64.h"
#include "sdm1024/byte_telemetry.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>
static const lsx_sdm1024_config selected = {
  {0x1.08968dfee69acp+0, 0x1.aa257f1817954p-2, 0x1.85caca10b4f56p-4, 0x1.03a2f5e006c44p-6, 0x1.db394203746cdp-10, 0x1.56cca6b79cb80p-13, 0x1.27025f6877d3ep-17, 0x1.b5c1ad6c64fcfp-22},
  {0x1.4b0f69135a8b8p-22, 0x0.0p+0, 0x1.4a32682450008p-19, 0x0.0p+0, 0x1.6de316d301b7fp-18, 0x0.0p+0, 0x1.f15a41d9fc7d1p-18, 0x0.0p+0},
  -0x1.47ae147ae147bp-4, 8
};
#define DECL(p,t) extern size_t lsx_sdm1024_##p##_##t(const lsx_sdm1024_config *,lsx_sdm1024_state *,const double *,size_t,size_t,uint8_t *)
#define DECL2(p,t) DECL(p,t); extern size_t lsx_sdm1024_##p##_##t##_pair(const lsx_sdm1024_config *,lsx_sdm1024_state *,const double *,size_t,uint8_t *,size_t)
DECL(tree,portable);
#ifdef SDM1024_X86
DECL2(tree,avx); DECL2(tree,avx2);
DECL2(tree,vl); DECL2(tree,fma);
DECL2(tree,zmm);
#endif
#ifdef SDM1024_NEON
DECL2(tree,neon);
#endif
#define MONO(t) lsx_sdm1024_tree_##t
#define PAIR(t) lsx_sdm1024_tree_##t##_pair
#define CHOOSE(t) do {p->mono=MONO(t);p->pair=PAIR(t);p->backend="sdm1024-" #t;p->pair_backend="sdm1024-pair-" #t;} while(0)
int lsx_sdm1024_init(lsx_sdm1024 *p)
{
  const char *force=getenv("SOX_DSD_SDM1024_BACKEND");
  int automatic=!force || !strcmp(force,"auto");
  if (!p) return 1;
  memset(p,0,sizeof(*p));p->state.minpop=29;p->config=&selected;
  p->mono=MONO(portable);p->backend="sdm1024-portable";p->pair_backend="sdm1024-pair-portable";
#ifdef SDM1024_X86
  {
    unsigned f=lsx_dsd_features_host();
    int avx=!!(f&LSX_DSD_CPU_AVX1), avx2=!!(f&LSX_DSD_CPU_AVX2),
        fma=!!(f&LSX_DSD_CPU_FMA), zmm=!!(f&LSX_DSD_CPU_AVX512F);
    int vl=zmm && avx2 && __builtin_cpu_supports("avx512vl");
    /* The compiler can imply AVX2 when enabling AVX-512F. On an unusual
     * host lacking AVX2, refuse that tier. Exact FMA is only used explicitly.
     * The zmm objects are compiled for AVX-512F only, but GCC emits EVEX.256
     * VINSERTF32X4 (an AVX-512VL instruction) in them: zmm needs VL too. */
    if (automatic) {
      if (avx) CHOOSE(avx);
      if (avx2) CHOOSE(avx2);
      if (avx2 && zmm && vl) CHOOSE(zmm);
      if (vl) CHOOSE(vl);
      /* A forced backend runs its reference kernel only. */
      {
        const lsx_sdm_lanes *lanes=lsx_sdm_lanes_select();
        if (lanes) {p->lanes=lanes->dsd1024;p->alone=lanes->dsd1024_mono;}
      }
      return 0;
    }
    if (!strcmp(force,"avx") && avx) {CHOOSE(avx);return 0;}
    if (!strcmp(force,"avx2") && avx2) {CHOOSE(avx2);return 0;}
    if (!strcmp(force,"fma") && avx2 && fma) {CHOOSE(fma);return 0;}
    if (!strcmp(force,"vl") && vl) {CHOOSE(vl);return 0;}
    if (!strcmp(force,"zmm") && zmm && avx2 && vl) {CHOOSE(zmm);return 0;}
  }
#endif
#ifdef SDM1024_NEON
  /* Native qualification is outstanding; never silently select NEON. */
  if (!automatic && !strcmp(force,"neon")) {CHOOSE(neon);return 0;}
#endif
  return automatic || !strcmp(force,"portable") ? 0 : 1;
}
size_t lsx_sdm1024_process(lsx_sdm1024 *p,const double *x,size_t n,uint8_t *out)
{
  if (p->state.status) return 0;
  if (pcm_f64_check_dsp_env()!=PCM_F64_OK || n>UINT64_MAX-p->state.frames) {
    p->state.status=6;return 0;
  }
  return p->mono(p->config,&p->state,x,n,1,out);
}
size_t lsx_sdm1024_process_pair(lsx_sdm1024 *l,lsx_sdm1024 *r,const double *x,size_t n,uint8_t *out,size_t stride)
{
  lsx_sdm1024_state s[2]={l->state,r->state};
  size_t k;
  if (s[0].status || s[1].status) return 0;
  if (l->config!=r->config || l->pair!=r->pair || n>UINT64_MAX-s[0].frames || n>UINT64_MAX-s[1].frames ||
      pcm_f64_check_dsp_env()!=PCM_F64_OK) {l->state.status=r->state.status=6;return 0;}
  if (l->pair) k=l->pair(l->config,s,x,n,out,stride);
  else {
    /* Portable common-prefix transaction. Successful calls need no replay.
     * If one lane rejects earlier, replay only the accepted prefix in both
     * lanes; retain exactly the rejection(s) at the earliest frame. */
    size_t a=l->mono(l->config,&s[0],x,n,2,out), b=r->mono(r->config,&s[1],x+1,n,2,out+stride);
    k=a<b?a:b;
    if (a!=b) {
      unsigned lane=a<b?1u:0u;
      lsx_sdm1024 *p=lane?r:l;
      s[lane]=p->state;
      p->mono(p->config,&s[lane],x+lane,k,2,out+lane*stride);
    }
    /* The later-failing lane may have left bits past the prefix in the
     * final byte. Do not expose those bits as committed. */
    if (k&7) {uint8_t mask=(uint8_t)(0xffu<<(8-(k&7)));out[k/8]&=mask;out[stride+k/8]&=mask;}
  }
  l->state=s[0];r->state=s[1];return k;
}
/* Runs and ones of n decisions, as sdm1024/byte_telemetry.h counts them.
 * Whole words without a new longest run need no byte loop. */
static void telemetry(lsx_sdm1024_state *s,const uint64_t *w,size_t n)
{
  unsigned last=s->prev>0.?1u:0u;
  uint64_t run=s->run,maxrun=s->maxrun,ones=s->ones;
  for (;n;w+=2) {
    const uint64_t v=*w;
    unsigned i;
    if (n>=64 && maxrun && maxrun<64 && v && ~v && run<UINT64_MAX-64) {
      /* same: bit i is set if decisions i and i+1 are equal */
      uint64_t same=~(v^v<<1)&~UINT64_C(1);
      const uint64_t joined=(unsigned)__builtin_clzll(last?~v:v)+run;
      unsigned have=1,want=(unsigned)maxrun;
      while (same && have<want) {
        const unsigned step=have<want-have?have:want-have;
        same&=same<<step;have+=step;
      }
      if (!same && joined<=maxrun) {
        ones+=(unsigned)__builtin_popcountll(v);last=(unsigned)v&1u;
        run=(unsigned)__builtin_ctzll(last?~v:v);
        n-=64;continue;
      }
    }
    for (i=0;i<8 && n>=8;++i,n-=8) tele_byte((unsigned)(v>>(56-8*i))&255u,&last,&run,&maxrun,&ones);
    if (i<8 && n) {tele_bits((unsigned)(v>>(64-8*i-n))&((1u<<n)-1),(unsigned)n,&last,&run,&maxrun,&ones);n=0;}
  }
  s->run=run;s->maxrun=maxrun;s->ones=ones;
}
static int ready(const lsx_sdm1024 *p,size_t n)
{
  return p->lanes && !p->state.status && p->state.histn==28 && fabs(p->state.prev)==1. &&
      n<=UINT64_MAX-p->state.frames;
}
int lsx_sdm1024_block(lsx_sdm1024 *l,lsx_sdm1024 *r,const double *x,const double *y,size_t n,uint64_t *w)
{
  lsx_sdm1024 *p[2]={l,r?r:l};
  const unsigned channels=r?2:1;
  double z[18],peak[18];
  unsigned c,j,least[2],most[2];
  if (n>LSX_SDM_LANES_BLOCK || !ready(l,n) || !ready(p[1],n) || p[1]->lanes!=l->lanes ||
      pcm_f64_check_dsp_env()!=PCM_F64_OK) return 0;
  if (!r && l->alone) {
    const lsx_sdm1024_state *s=&l->state;
    double one[9],top[9];
    memcpy(one,s->s,8*sizeof(*one));one[8]=s->prev;
    memcpy(top,s->peak,8*sizeof(*top));top[8]=s->vpeak;
    if (!l->alone(one,top,x,n,w)) return 0;
    for (j=0;j<9;++j) {z[2*j]=one[j];peak[2*j]=top[j];}
  } else for (c=0;c<2;++c) {
    const lsx_sdm1024_state *s=&p[c]->state;
    for (j=0;j<8;++j) {z[2*j+c]=s->s[j];peak[2*j+c]=s->peak[j];}
    z[16+c]=s->prev;peak[16+c]=s->vpeak;
  }
  if ((r || !l->alone) && !l->lanes(z,peak,x,r?y:x,n,w)) return 0;
  for (c=0;c<channels;++c) {
    lsx_sdm_lanes_population(p[c]->state.hist,w+c,n,&least[c],&most[c]);
    if (least[c]<4 || most[c]>24) return 0;
  }
  for (c=0;c<channels;++c) {
    lsx_sdm1024_state *s=&p[c]->state;
    telemetry(s,w+c,n);
    for (j=0;j<8;++j) {s->s[j]=z[2*j+c];s->peak[j]=peak[2*j+c];}
    s->prev=z[16+c];s->vpeak=peak[16+c];
    s->hist=lsx_sdm_lanes_history(s->hist,w+c,n);
    s->pop=(uint32_t)__builtin_popcountll(s->hist);
    if (least[c]<s->minpop) s->minpop=least[c];
    if (most[c]>s->maxpop) s->maxpop=most[c];
    s->frames+=n;
  }
  return 1;
}
