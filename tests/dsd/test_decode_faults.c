/* P06 allocation-failure injection, compiled against the unchanged
 * production decoder source, with its private tracked allocator intercepted. The private code
 * is included as in the inherited P01 writer fault-injection test. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned calls, fail_at, track;
static size_t requested;
static void *live[32];
static size_t live_count;
static unsigned unknown_frees;
static void *fault_calloc(size_t n,size_t sz)
{
  void *p;
  if (++calls == fail_at) return NULL;
  p = calloc(n,sz);
  if (p) {
    if (live_count == sizeof(live)/sizeof(live[0])) abort();
    live[live_count++] = p;
    if (track) requested += n * sz;
  }
  return p;
}
static void fault_free(void *p)
{
  if (p) {
    size_t i;
    for (i=0;i<live_count && live[i]!=p;i++) {}
    if (i==live_count) { ++unknown_frees; return; }
    live[i]=live[--live_count];
  }
  free(p);
}
#include "sox_i.h"
#define lsx_dsd_calloc fault_calloc
#define lsx_dsd_free fault_free
#include "../../src/dsd_decode.c"
#undef lsx_dsd_free
#undef lsx_dsd_calloc
/* Include the public adapter too for simulated clock-boundary testing. */
#include "../../src/dsd_public.c"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"P06 allocation test line %d: %s\n",__LINE__,#x); return 1; \
  } ++checks; } while (0)
int main(int argc, char **argv)
{
  unsigned high_memory = argc==2 && !strcmp(argv[1],"--high-memory");
  if (argc!=1 && !high_memory) return 2;
  unsigned checks=0, creation_calls;
  const char *bounds_case=getenv("DSD_BOUNDS_CASE");
  lsx_dsd_reconstruction *ctx=NULL;
  /* Simulate the native count one frame below the real front-end limit.
   * A two-frame offer must preserve the last valid prefix, then latch the
   * same error as the private path. No giant stream or buffer is needed. */
  for (unsigned mode=0; mode<2; ++mode) {
    sox_dsd_decode_options_t opt;
    sox_dsd_decoder_t *pub=NULL;
    sox_sample_t input[4]={SOX_SAMPLE_MAX,-SOX_SAMPLE_MAX,
                          -SOX_SAMPLE_MAX,SOX_SAMPLE_MAX};
    double output[2]={1,2};
    size_t in=2, out=1;
    uint64_t limit;
    sox_dsd_status_t st;
    sox_dsd_packed_block_t b;
    uint8_t packed[2]={0x69,0x96};
    const char *which=getenv("DSD_PUBLIC_CLOCK_CASE");
    if (which && atoi(which)!=(int)mode) continue;
    sox_dsd_decode_options_init(&opt);
    opt.native_hz=2822400; opt.output_hz=48000; opt.channels=2;
    CHECK(sox_dsd_decoder_create(&opt,&pub)==SOX_DSD_OK);
    limit=lsx_dsd_reconstruction_real_frame_limit(pub->front);
    pub->native_frames=pub->front->real_frames=limit-1;
    pub->front->holding=0;
    if (mode) {
      sox_dsd_packed_block_init(&b);
      b.data=packed;b.bytes=2;b.frames=8;b.channels=2;b.byte_stride=2;
      b.channel_stride=1;b.bit_order=SOX_DSD_PACKED_MSB;b.last_valid_bits=8;
      CHECK(lsx_dsd_packed_validate(&b));
      st=sox_dsd_decoder_process_packed(pub,&b,0,&in,output,&out);
    } else st=sox_dsd_decoder_process(pub,input,&in,output,&out);
    CHECK(st==SOX_DSD_NUMERIC_ERROR && !in && !out);
    CHECK(pub->native_frames==limit && pub->front->real_frames==limit);
    CHECK(pub->native_limit==limit);
    CHECK(output[0]==1 && output[1]==2);
    out=1;
    CHECK(sox_dsd_decoder_finish(pub,output,&out)==SOX_DSD_NUMERIC_ERROR && !out);
    sox_dsd_decoder_destroy(pub);
    CHECK(live_count==0 && unknown_frees==0);
  }
  if (getenv("DSD_PUBLIC_CLOCK_CASE")) return 0;
  /* The reconstruction is the front end of the 64-channel public API.
   * Invalid channel counts must fail before any heap request. */
  calls=0;fail_at=1;
  CHECK(lsx_dsd_reconstruction_create(45158400,LSX_DSD_PROFILE_WIDEBAND,65,&ctx)==SOX_DSD_BAD_ARGUMENT);
  CHECK(ctx==NULL && calls==0);
  CHECK(lsx_dsd_reconstruction_create(45158400,LSX_DSD_PROFILE_WIDEBAND,UINT32_MAX,&ctx)==SOX_DSD_BAD_ARGUMENT);
  CHECK(ctx==NULL && calls==0);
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
    CHECK(live_count==0 && unknown_frees==0);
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
    size_t live_before=live_count;
    CHECK(lsx_dsd_reconstruction_info_get(ctx,&before)==SOX_DSD_OK);
    calls=0;fail_at=f;
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,2,3)==SOX_DSD_NUMERIC_ERROR);
    CHECK(calls==4);
    CHECK(lsx_dsd_reconstruction_info_get(ctx,&after)==SOX_DSD_OK);
    CHECK(before.allocated_bytes==after.allocated_bytes);
    CHECK(ctx->pre_frames==0 && ctx->post_frames==0);
    CHECK(live_count==live_before && unknown_frees==0);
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
  CHECK(live_count==0 && unknown_frees==0);
  /* Impossible buffer extents must be rejected before any input read or
   * output write. Use zero input or an invalid first sample so the parent
   * test never accesses a fabricated large buffer. */
  for (unsigned mode=0; mode<4; ++mode) {
    if (bounds_case && atoi(bounds_case)!=(int)mode) continue;
    sox_sample_t input[2]={0,0};
    double output[2]={1,2};
    size_t in=mode==0 ? SIZE_MAX/sizeof(sox_sample_t)/2+1 : 0;
    size_t out=mode==0 ? 1 : SIZE_MAX/sizeof(double)/2+1;
    sox_dsd_status_t status;
    sox_dsd_packed_block_t b;
    uint8_t packed[2]={0x69,0x69};
    CHECK(lsx_dsd_reconstruction_create(2822400,LSX_DSD_PROFILE_MASTERING,2,&ctx)==SOX_DSD_OK);
    if (mode==2) {
      sox_dsd_packed_block_init(&b);
      b.data=packed; b.bytes=2; b.frames=8; b.channels=2; b.byte_stride=2;
      b.channel_stride=1; b.bit_order=SOX_DSD_PACKED_MSB; b.last_valid_bits=8;
      CHECK(lsx_dsd_packed_validate(&b));
      status=lsx_dsd_reconstruction_process_packed(ctx,&b,0,&in,output,&out);
    } else if (mode==3) status=lsx_dsd_reconstruction_finish(ctx,output,&out);
    else status=lsx_dsd_reconstruction_process(ctx,input,&in,output,&out);
    CHECK(status==SOX_DSD_NUMERIC_ERROR);
    CHECK(!in && !out && output[0]==1 && output[1]==2);
    CHECK(ctx->real_frames==0 && !ctx->finish_started);
    out=1; CHECK(lsx_dsd_reconstruction_finish(ctx,output,&out)==SOX_DSD_NUMERIC_ERROR && !out);
    lsx_dsd_reconstruction_destroy(ctx);
    CHECK(live_count==0 && unknown_frees==0);
  }
  /* The leading and trailing synthetic decisions share the stage clock
   * with real input. Simulate the boundary without allocating or feeding
   * a huge stream; a zero-input call must refuse an out-of-range clock. */
  for (unsigned mode=0; mode<3; ++mode) {
    if (bounds_case && atoi(bounds_case)!=(int)mode+4) continue;
    sox_sample_t input[2]={SOX_SAMPLE_MAX,-SOX_SAMPLE_MAX};
    double output[2]={1,2};
    size_t in=0,out=1;
    sox_dsd_status_t status;
    sox_dsd_packed_block_t b;
    uint8_t packed[2]={0x69,0x69};
    CHECK(lsx_dsd_reconstruction_create(2822400,LSX_DSD_PROFILE_MASTERING,2,&ctx)==SOX_DSD_OK);
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,2,3)==SOX_DSD_OK);
    ctx->holding=0;
    ctx->real_frames=UINT64_MAX-ctx->info.delay_native_frames-ctx->info.factor-
        ctx->pre_len-ctx->post_frames*ctx->info.factor+1;
    if (mode==1) {
      sox_dsd_packed_block_init(&b);
      b.data=packed; b.bytes=2; b.frames=8; b.channels=2; b.byte_stride=2;
      b.channel_stride=1; b.bit_order=SOX_DSD_PACKED_MSB; b.last_valid_bits=8;
      CHECK(lsx_dsd_packed_validate(&b));
      status=lsx_dsd_reconstruction_process_packed(ctx,&b,0,&in,output,&out);
    } else if (mode==2) {
      /* The parent would try to drain its simulated stream, so this
       * particular failure test uses an impossible leading count and
       * a completed output clock to keep the operation bounded. */
      ctx->emitted=ctx->real_frames/ctx->info.factor+1+5;
      status=lsx_dsd_reconstruction_finish(ctx,output,&out);
    } else status=lsx_dsd_reconstruction_process(ctx,input,&in,output,&out);
    CHECK(status==SOX_DSD_NUMERIC_ERROR);
    CHECK(!in && !out && output[0]==1 && output[1]==2 && !ctx->finish_started);
    out=1; CHECK(lsx_dsd_reconstruction_finish(ctx,output,&out)==SOX_DSD_NUMERIC_ERROR && !out);
    lsx_dsd_reconstruction_destroy(ctx);
    CHECK(live_count==0 && unknown_frees==0);
  }
  {
    double output[2]={1,2};
    size_t in=0,out=1;
    CHECK(lsx_dsd_reconstruction_create(2822400,LSX_DSD_PROFILE_MASTERING,2,&ctx)==SOX_DSD_OK);
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,2,3)==SOX_DSD_OK);
    ctx->holding=0;
    ctx->real_frames=UINT64_MAX-ctx->info.delay_native_frames-ctx->info.factor-
        ctx->pre_len-ctx->post_frames*ctx->info.factor;
    CHECK(lsx_dsd_reconstruction_process(ctx,NULL,&in,output,&out)==SOX_DSD_NEED_INPUT);
    CHECK(!in && !out && output[0]==1 && output[1]==2);
    lsx_dsd_reconstruction_destroy(ctx);
    CHECK(live_count==0 && unknown_frees==0);
  }
  /* Compare the exact checked arithmetic with an independent 64-bit sum
   * on both sides of the 32-bit aggregate boundary. Individual arrays fit
   * there, but their aggregate need not. */
  for (uint64_t length=4000000; length<=4200000; length+=200000) {
    const uint64_t exact = (2u*64u*length + 2u*length +
        262144u + 4u*(2048u+1u) + 4u*2048u) * 8u;
    size_t sum=0;
    CHECK(edge_array_bytes(64,262144,length,length,length,UINT32_MAX,&sum)
          ==(exact<=UINT32_MAX));
    if (exact<=UINT32_MAX) CHECK(sum==exact);
  }
  /* Actual allocations for the high-rate wideband 44.1-kHz profile.
   * This measures requested storage, not resident pages or total job RSS. */
  for (unsigned ch=1;ch<=(high_memory?64u:2u);ch*=2) {
    lsx_dsd_reconstruction_info before,after;
    size_t base, transition;
    uint64_t P=12800; /* 400 * 1411200 / 44100, already a whole ratio step */
    calls=0;fail_at=0;requested=0;track=1;ctx=NULL;
    CHECK(lsx_dsd_reconstruction_create(45158400,LSX_DSD_PROFILE_WIDEBAND,ch,&ctx)==SOX_DSD_OK);
    CHECK(lsx_dsd_reconstruction_info_get(ctx,&before)==SOX_DSD_OK);
    CHECK(before.allocated_bytes==requested);
    base=requested;
    CHECK(lsx_dsd_reconstruction_set_edge_frames(ctx,P,P)==SOX_DSD_OK);
    transition=requested;
    CHECK(lsx_dsd_reconstruction_info_get(ctx,&after)==SOX_DSD_OK);
    CHECK(after.allocated_bytes<=transition);
    CHECK(after.allocated_bytes==
        sizeof(*ctx)+ch*sizeof(uint64_t)+
        ch*ctx->info.stages*sizeof(stage_state)+ch*sizeof(double)+
        (ch+1u)*ctx->hist_words*sizeof(uint64_t)+ch*sizeof(uint64_t)+
        ch*(ctx->pre_len+ctx->tail_len)*sizeof(double)+
        (ctx->warm_len+ctx->pre_len)*sizeof(double)+
        lsx_dsd_edge_work_doubles(ctx->hist_bits,
            (ctx->tail_len>ctx->warm_len+ctx->pre_len?ctx->tail_len:ctx->warm_len+ctx->pre_len))*sizeof(double)+
        (LSX_DSD_ALIGN-1)+
        ch*(ctx->info.stages-1u)*ring_stride(hb.taps)*sizeof(double)+
        ch*ring_stride(wide.taps)*sizeof(double));
    printf("DSD1024 wideband 44100 ch=%u base=%zu replacement=%zu peak=%zu steady=%zu\n",
        ch,base,transition-base,transition,after.allocated_bytes);
    track=0;lsx_dsd_reconstruction_destroy(ctx);
    CHECK(live_count==0 && unknown_frees==0);
  }
  printf("P06 allocation cleanup/alignment PASS (%u assertions; 10 create and 4 edge replacement failures)\n",checks);
  return 0;
}
