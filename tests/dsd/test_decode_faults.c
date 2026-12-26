/* P06 allocation-failure injection, compiled against the unchanged
 * production decoder source, with only calloc intercepted. The private code
 * is included as in the inherited P01 writer fault-injection test. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned calls, fail_at;
static void *fault_calloc(size_t n,size_t sz)
{
  if (++calls == fail_at) return NULL;
  return calloc(n,sz);
}
#define calloc fault_calloc
#include "../../src/dsd_decode.c"
#undef calloc

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"P06 allocation test line %d: %s\n",__LINE__,#x); return 1; \
  } ++checks; } while (0)
int main(void)
{
  unsigned checks=0, creation_calls;
  lsx_dsd_reconstruction *ctx=NULL;
  /* Measure the complete successful allocation sequence before injecting. */
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_create(11289600,LSX_DSD_PROFILE_MASTERING,6,&ctx)==SOX_DSD_OK);
  creation_calls=calls;
  CHECK(creation_calls==10);
  lsx_dsd_reconstruction_destroy(ctx);ctx=NULL;
  for (unsigned f=1;f<=creation_calls;f++) {
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_create(11289600,LSX_DSD_PROFILE_MASTERING,6,&ctx)
          ==SOX_DSD_NUMERIC_ERROR);
    CHECK(ctx==NULL);
    CHECK(calls>=f && calls<=creation_calls);
    /* Sanitizers detect leaked partial allocations after every injected failure. */
  }
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_create(11289600,LSX_DSD_PROFILE_MASTERING,6,&ctx)==SOX_DSD_OK);
  CHECK(ctx!=NULL);
  CHECK(calls==creation_calls);
  CHECK((uintptr_t)ctx->histories % LSX_DSD_ALIGN == 0);
  for (unsigned c=0;c<6;c++)for (unsigned j=0;j<ctx->info.stages;j++)
    CHECK((uintptr_t)ctx->stages[c*ctx->info.stages+j].ring % LSX_DSD_ALIGN == 0);
  /* Each optional replacement allocation must leave the original
   * usable context and its accounting unchanged on refusal. */
  for (unsigned f=1;f<=4;f++) {
    lsx_dsd_reconstruction_info before, after;
    CHECK(lsx_dsd_reconstruction_info_get(ctx,&before)==SOX_DSD_OK);
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,2,3)==SOX_DSD_NUMERIC_ERROR);
    CHECK(calls==4);
    CHECK(lsx_dsd_reconstruction_info_get(ctx,&after)==SOX_DSD_OK);
    CHECK(before.allocated_bytes==after.allocated_bytes);
    CHECK(ctx->pre_frames==0 && ctx->post_frames==0);
  }
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,2,3)==SOX_DSD_OK);
  CHECK(calls==4);
  {
    double output[6]={1,2,3,4,5,6};
    size_t count=1;
    CHECK(lsx_dsd_reconstruction_finish(ctx,output,&count)==SOX_DSD_DONE);
    CHECK(count==0 && output[0]==1 && output[5]==6);
    count=1;
    CHECK(lsx_dsd_reconstruction_finish(ctx,output,&count)==SOX_DSD_DONE);
    CHECK(count==0);
  }
  lsx_dsd_reconstruction_destroy(ctx);
  printf("P06 allocation cleanup/alignment PASS (%u assertions; 10 create and 4 edge replacement failures)\n",checks);
  return 0;
}
