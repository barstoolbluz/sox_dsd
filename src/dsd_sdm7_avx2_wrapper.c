/* Preserve the frozen donor and its build flags. */
#include <stdint.h>
extern int lsx_dsd_memory_claim(uint64_t);
extern void lsx_dsd_memory_release(uint64_t);
#define lsx_avx2_fast_pool_create lsx_unmetered_avx2_create
#define lsx_avx2_fast_pool_destroy lsx_unmetered_avx2_destroy
#include "sdm7/avx2_fast.c"
#undef lsx_avx2_fast_pool_create
#undef lsx_avx2_fast_pool_destroy
#ifdef SDM7_AVX2_WORKERS
void *lsx_avx2_fast_pool_create(const int *cpus,unsigned count)
{
  void *pool;
  if (!lsx_dsd_memory_claim(sizeof(avx2_pool))) return NULL;
  pool=lsx_unmetered_avx2_create(cpus,count);
  if (!pool) lsx_dsd_memory_release(sizeof(avx2_pool));
  return pool;
}
void lsx_avx2_fast_pool_destroy(void *pool)
{
  if (pool) {
    lsx_unmetered_avx2_destroy(pool);
    lsx_dsd_memory_release(sizeof(avx2_pool));
  }
}
#endif
