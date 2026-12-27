/* Requested-byte ownership, transient overlap and legacy padding charge. */
#include "sox_i.h"
#include "rate_internal.h"
#include <pthread.h>
extern void lsx_dsd_memory_begin(void) __attribute__((weak));
extern uint64_t lsx_dsd_memory_used(void) __attribute__((weak));
extern void *lsx_dsd_malloc(size_t) __attribute__((weak));
extern void *lsx_dsd_realloc(void *,size_t) __attribute__((weak));
extern void lsx_dsd_free(void *) __attribute__((weak));
extern int lsx_dsd_memory_claim(uint64_t) __attribute__((weak));
extern void lsx_dsd_memory_release(uint64_t) __attribute__((weak));
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
static void *claim(void *unused)
{
  (void)unused;
  return (void *)(uintptr_t)lsx_dsd_memory_claim(700*1024);
}
int main(void)
{
  void *a,*b;
  pthread_t p,q;
  unsigned char *ptr;
  lsx_rate_f64_t *r=NULL,*s=NULL;
  lsx_rate_f64_config cfg={48000,48000,180.,95.,50};
  uint64_t used;
  CHECK(lsx_dsd_memory_begin && lsx_dsd_memory_used && lsx_dsd_malloc);
  CHECK(!setenv("P63_MEM_KB","1024",1));
  lsx_dsd_memory_begin();
  CHECK(lsx_dsd_memory_used()==0);
  ptr=lsx_dsd_malloc(700*1024);CHECK(ptr);ptr[0]=31;ptr[700*1024-1]=17;
  used=lsx_dsd_memory_used();
  CHECK(used>=700*1024 && !lsx_dsd_realloc(ptr,400*1024));
  CHECK(lsx_dsd_memory_used()==used && ptr[0]==31 && ptr[700*1024-1]==17);
  lsx_dsd_free(ptr);CHECK(!lsx_dsd_memory_used());
  CHECK(!pthread_create(&p,NULL,claim,NULL) && !pthread_create(&q,NULL,claim,NULL));
  CHECK(!pthread_join(p,&a) && !pthread_join(q,&b));
  CHECK((uintptr_t)a+(uintptr_t)b==1);
  lsx_dsd_memory_release(700*1024);
  CHECK(lsx_rate_f64_create_legacy_effect(&cfg,&r)==SOX_DSD_OK);
  used=lsx_dsd_memory_used();CHECK(used>=128*sizeof(double));
  CHECK(lsx_rate_f64_clone_pristine(r,&s)==SOX_DSD_OK);
  CHECK(lsx_dsd_memory_used()==2*used);
  lsx_rate_f64_destroy(r);lsx_rate_f64_destroy(s);
  CHECK(!lsx_dsd_memory_used());
  {
    lsx_rate_f64_checkpoint *saved=NULL;
    double input[513]={0},output[2048];
    size_t n=513,m=2048;
    cfg.output_hz=96000;
    CHECK(lsx_rate_f64_create_legacy_effect(&cfg,&r)==SOX_DSD_OK);
    CHECK(lsx_rate_f64_clone_pristine(r,&s)==SOX_DSD_OK);
    CHECK(lsx_rate_f64_save(r,&saved));
    CHECK(lsx_rate_f64_process(r,input,&n,output,&m)==SOX_DSD_NEED_INPUT && n==513);
    CHECK(lsx_rate_f64_restore_ready(r,saved));
    lsx_rate_f64_restore(r,saved);
    lsx_rate_f64_checkpoint_destroy(saved);
    lsx_rate_f64_destroy(r);lsx_rate_f64_destroy(s);
    clear_fft_cache();
    CHECK(!lsx_dsd_memory_used());
  }
  puts("transient overlap, concurrent budget claims, legacy batch per lane, real SRC checkpoint and cleanup: PASS");
  return 0;
}
