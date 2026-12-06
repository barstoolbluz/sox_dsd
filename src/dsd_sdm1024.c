/* R6 frozen tree-sum controller with R10 isolated native kernels. Dispatch once per stream. */
#include "dsd_sdm1024.h"
#include "dsd_kernels.h"
#include "pcm_f64.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>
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
     * host lacking AVX2, refuse that tier. Exact FMA is only used explicitly. */
    if (automatic) {
      if (avx) CHOOSE(avx);
      if (avx2) CHOOSE(avx2);
      if (avx2 && zmm) CHOOSE(zmm);
      if (vl) CHOOSE(vl);
      return 0;
    }
    if (!strcmp(force,"avx") && avx) {CHOOSE(avx);return 0;}
    if (!strcmp(force,"avx2") && avx2) {CHOOSE(avx2);return 0;}
    if (!strcmp(force,"fma") && avx2 && fma) {CHOOSE(fma);return 0;}
    if (!strcmp(force,"vl") && vl) {CHOOSE(vl);return 0;}
    if (!strcmp(force,"zmm") && zmm && avx2) {CHOOSE(zmm);return 0;}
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
const char *lsx_sdm1024_status_reason(unsigned s)
{
  switch(s) {case 0:return "ok";case 1:return "input admission";case 2:return "quantizer input bound";
    case 3:return "physical coordinate bound";case 4:return "population bound";
    case 6:return "floating-point environment or stream invariant";default:return "unknown failure";}
}
