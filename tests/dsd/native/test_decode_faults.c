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
#include "../../../src/dsd_decode.c"
#undef calloc

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"P06 allocation test line %d: %s\n",__LINE__,#x); return 1; \
  } ++checks; } while (0)
/* Expected allocation count when allocation f fails (0: none fails). The
 * cascade context: the context, then stages, frame and rings (checked
 * together), then the edge continuation storage (history ring, its linear
 * copy, accumulators, end continuation, start continuation, prediction
 * work; checked together). */
static unsigned cascade_calls(unsigned f)
{
  return f==1 ? 1u : f>=2 && f<=4 ? 4u : 10u;
}
/* The lut context: the context, frame scratch, the six edge allocations,
 * then the lut state, its arena and its start continuation. */
static unsigned lut_calls(unsigned f)
{
  return f==1 ? 1u : f==2 ? 2u : f>=3 && f<=8 ? 8u : f==9 ? 9u : 11u;
}

int main(void)
{
  unsigned checks=0,injected=0;
  lsx_dsd_reconstruction *ctx=NULL;
  for (unsigned f=1;f<=10;f++) {
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_create_kernel(11289600,LSX_DSD_PROFILE_MASTERING,6,
          "scalar",&ctx)==SOX_DSD_NUMERIC_ERROR);
    CHECK(ctx==NULL);
    CHECK(calls==cascade_calls(f));
    ++injected;
    /* Sanitizers detect leaked partial allocations after every injected failure. */
  }
  for (unsigned f=1;f<=11;f++) {
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_create_kernel(2822400,LSX_DSD_PROFILE_MASTERING,2,
          "lut",&ctx)==SOX_DSD_NUMERIC_ERROR);
    CHECK(ctx==NULL);
    CHECK(calls==lut_calls(f));
    ++injected;
  }
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_create_kernel(2822400,LSX_DSD_PROFILE_MASTERING,2,
        "lut",&ctx)==SOX_DSD_OK);
  CHECK(calls==lut_calls(0));
  /* Edge frames: the lut start continuation (lut) or the continued
   * decisions (cascade), end continuation, start scratch and work, checked
   * together. A failure leaves the context as it was. */
  for (unsigned f=1;f<=4;f++) {
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,735,735)==SOX_DSD_NUMERIC_ERROR);
    CHECK(calls==4 && ctx->pre_frames==0 && ctx->lut->off==ctx->warm_len);
    ++injected;
  }
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,735,735)==SOX_DSD_OK);
  CHECK(ctx->pre_frames==735 && ctx->lut->off==ctx->warm_len+735u*32u);
  lsx_dsd_reconstruction_destroy(ctx);
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_create_kernel(11289600,LSX_DSD_PROFILE_MASTERING,6,
        "scalar",&ctx)==SOX_DSD_OK);
  CHECK(ctx!=NULL);
  CHECK(calls==cascade_calls(0));
  CHECK((uintptr_t)ctx->histories % LSX_DSD_ALIGN == 0);
  for (unsigned c=0;c<6;c++)for (unsigned j=0;j<ctx->info.stages;j++)
    CHECK((uintptr_t)ctx->stages[c*ctx->info.stages+j].ring % LSX_DSD_ALIGN == 0);
  for (unsigned f=1;f<=4;f++) {
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,1470,1470)==SOX_DSD_NUMERIC_ERROR);
    CHECK(calls==4 && ctx->pre_frames==0 && !ctx->pre);
    ++injected;
  }
  calls=0;fail_at=0;
  CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,1470,1470)==SOX_DSD_OK);
  CHECK(ctx->pre_frames==1470 && ctx->pre);
  lsx_dsd_reconstruction_destroy(ctx);
  printf("P06 allocation cleanup/alignment PASS (%u assertions; %u injected failures)\n",
         checks,injected);
  return 0;
}
