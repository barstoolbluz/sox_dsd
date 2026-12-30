/* Accounting boundary for the frozen weighted donor; its ABI and source
 * remain unchanged. sizeof is evaluated in the same translation unit. */
#include <stdint.h>
extern int lsx_dsd_memory_claim(uint64_t);
extern void lsx_dsd_memory_release(uint64_t);
#define lsx_weighted_r9_spec_create lsx_unmetered_weighted_create
#define lsx_weighted_r9_spec_destroy lsx_unmetered_weighted_destroy
#include "sdm7/weighted.c"
#undef lsx_weighted_r9_spec_create
#undef lsx_weighted_r9_spec_destroy
void *lsx_weighted_r9_spec_create(const int *cpus,int n,int depth,int work,int plurality)
{
  void *pool;
  if (!lsx_dsd_memory_claim(sizeof(r9_pool))) return NULL;
  pool=lsx_unmetered_weighted_create(cpus,n,depth,work,plurality);
  if (!pool) lsx_dsd_memory_release(sizeof(r9_pool));
  return pool;
}
void lsx_weighted_r9_spec_destroy(void *pool)
{
  if (pool) {
    lsx_unmetered_weighted_destroy(pool);
    lsx_dsd_memory_release(sizeof(r9_pool));
  }
}
