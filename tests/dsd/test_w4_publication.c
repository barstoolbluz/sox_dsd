/* Exercise actual encoder and transcode publication boundaries with
 * test-only corruption. No change to controller arithmetic or API. */
#include "sox_i.h"
#include "dsd_f64.h"
#include "dsd_packed.h"
#include <inttypes.h>
#include <math.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do {++checks;if (!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;}} while(0)

/* Invalid private calls must retire an earlier descriptor as well. */
static int invalid_descriptor(void)
{
  sox_dsd_packed_block_t b;
  lsx_dsd_f64_encoder e={0};
  uint8_t prior=0x80; size_t n=0,m=1;
  sox_dsd_packed_block_init(&b);b.data=&prior;b.bytes=b.frames=1;
  CHECK(lsx_dsd_f64_encode_process_owned_packed(NULL,NULL,&n,0,0,&b,&m)==SOX_DSD_BAD_ARGUMENT);
  CHECK(!b.data && !b.bytes && !b.frames);
  b.data=&prior;b.bytes=b.frames=1;
  CHECK(lsx_dsd_f64_encode_process_owned_packed(&e,NULL,NULL,0,0,&b,&m)==SOX_DSD_BAD_ARGUMENT);
  CHECK(!b.data && !b.bytes && !b.frames);
  b.data=&prior;b.bytes=b.frames=1;
  CHECK(lsx_dsd_f64_encode_finish_packed(NULL,&b,&m)==SOX_DSD_BAD_ARGUMENT);
  CHECK(!b.data && !b.bytes && !b.frames);
  b.data=&prior;b.bytes=b.frames=1;
  CHECK(lsx_dsd_f64_encode_finish_packed(&e,&b,NULL)==SOX_DSD_BAD_ARGUMENT);
  CHECK(!b.data && !b.bytes && !b.frames);
  return 0;
}

static int late_encoder(void)
{
  lsx_dsd_f64_encoder e={0},r={0};sox_dsd_packed_block_t b;
  double in[256];sox_sample_t bits[512];size_t at=0,i;uint64_t published=0;
  int rejected=0;sox_dsd_status_t st,rs;
  for(i=0;i<256;++i)in[i]=.13*sin(i*.07);
  CHECK(lsx_dsd_f64_encode_init(&e,48000,2822400,1,.5,1.,true)==SOX_DSD_OK);
  CHECK(lsx_dsd_f64_encode_init(&r,48000,2822400,1,.5,1.,true)==SOX_DSD_OK);
  while(at<256){size_t n=256-at,m=511,rn=n,rm=m;
    st=lsx_dsd_f64_encode_process_owned_packed(&e,in+at,&n,0,at,&b,&m);
    rs=lsx_dsd_f64_encode_process_owned(&r,in+at,&rn,0,at,bits,&rm);
    CHECK((st==SOX_DSD_NEED_INPUT || st==SOX_DSD_NEED_OUTPUT) && st==rs && n==rn && m==rm && (n||m));
    if(m){CHECK(lsx_dsd_packed_validate(&b));for(i=0;i<m;++i)CHECK(lsx_dsd_packed_bit(&b,i,0)==(bits[i]>0));}
    at+=n;published+=m;
  }
  /* Count error is intentionally late: reference commits its last native
   * decisions and sets output count before rejecting the wrong total. */
  ++e.source_frames;++r.source_frames;
  for(i=0;i<1000;++i){size_t m=511,rm=m;uint64_t before=e.encoded_frames;
    st=lsx_dsd_f64_encode_finish_packed(&e,&b,&m);rs=lsx_dsd_f64_encode_finish(&r,bits,&rm);
    CHECK(st==rs && m==rm && e.encoded_frames==r.encoded_frames);
    if(st==SOX_DSD_NUMERIC_ERROR){
      CHECK(m>0 && e.encoded_frames==before+m && before==published);
      CHECK(!b.data && !b.frames && !b.bytes);rejected=1;
      printf("late_encoder_rejected_frames=%zu\n",m);break;
    }
    CHECK(st==SOX_DSD_NEED_OUTPUT && m>0 && lsx_dsd_packed_validate(&b));published+=m;
  }
  CHECK(rejected && e.error==SOX_DSD_NUMERIC_ERROR);
  {size_t m=512;CHECK(lsx_dsd_f64_encode_finish_packed(&e,&b,&m)==SOX_DSD_NUMERIC_ERROR && !m && !b.data);}
  lsx_dsd_f64_encode_destroy(&e);lsx_dsd_f64_encode_destroy(&r);return 0;
}

typedef struct {lsx_dsd_f64_transcode *t;uint64_t outer_start;int fired;} injection;
static void poison_later_fifo(void *opaque,const double *words,size_t frames,unsigned channels)
{
  injection *x=opaque;
  /* Callback observes the already transformed FIFO; corrupt only a later
   * admission after the SAME outer call accepted an earlier encoder span. */
  if(!x->fired && frames && x->t->encoder.encoded_frames>x->outer_start){
    x->t->fifo[(frames-1)*channels+channels-1]=NAN;x->fired=1;
  }
  (void)words;
}
static void opts_init(sox_dsd_decode_options_t *o)
{
  sox_dsd_decode_options_init_extended(o);o->native_hz=2822400;o->output_hz=96000;o->channels=1;
  o->profile=SOX_DSD_DECODE_MASTERING;o->level=SOX_DSD_LEVEL_PRESERVE;o->bandwidth=SOX_DSD_BANDWIDTH_ADAPT;
}
static int transcode_failure(int finish_mismatch)
{
  lsx_dsd_f64_transcode t={0};sox_dsd_decode_options_t o;
  sox_sample_t input[4096],output[512];const uint64_t total=400003;uint64_t seen=0,published=0;
  injection x={&t,0,0};unsigned tries=0;int rejected=0;
  opts_init(&o);
  CHECK(lsx_dsd_f64_transcode_init(&t,&o,1,total,NULL,0,NULL,2822400,1.,1.,true,false,1)==SOX_DSD_OK);
  if(!finish_mismatch)lsx_dsd_f64_transcode_observe_pcm(&t,poison_later_fifo,&x);
  while(seen<total){size_t n=(size_t)min(total-seen,(uint64_t)array_length(input)),m=512;sox_dsd_status_t st;
    for(size_t i=0;i<n;++i)input[i]=((seen+i)&1)?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    x.outer_start=t.encoder.encoded_frames;
    st=lsx_dsd_f64_transcode_process(&t,input,NULL,0,&n,output,&m);
    if(st==SOX_DSD_NUMERIC_ERROR){
      CHECK(!finish_mismatch && x.fired && n==0 && m==0 && t.encoder.encoded_frames>x.outer_start);
      CHECK(published==x.outer_start);rejected=1;
      printf("transcode_rejected_internal_frames=%" PRIu64 "\n",t.encoder.encoded_frames-x.outer_start);break;
    }
    CHECK((st==SOX_DSD_NEED_INPUT || st==SOX_DSD_NEED_OUTPUT) && (n||m));
    seen+=n;published+=m;CHECK(published==t.encoder.encoded_frames);
  }
  if(finish_mismatch){
    /* Only corrupt the wrapper count, after PCM EOF acceptance. The encoder
     * still finishes on exact native words; wrapper must reject its result. */
    for(tries=0;tries<100000;++tries){size_t m=511;sox_dsd_status_t st;uint64_t before=t.encoder.encoded_frames;
      if(t.pcm_done && !x.fired){++t.pcm.output_frames;x.fired=1;}
      st=lsx_dsd_f64_transcode_finish(&t,output,&m);
      if(st==SOX_DSD_NUMERIC_ERROR){CHECK(x.fired && m==0 && t.encoder.encoded_frames>before && before==published);rejected=1;
        printf("transcode_late_count_rejected_frames=%" PRIu64 "\n",t.encoder.encoded_frames-before);break;}
      CHECK(st==SOX_DSD_NEED_OUTPUT && m>0);published+=m;
    }
  }
  CHECK(rejected && t.error==SOX_DSD_NUMERIC_ERROR);
  {size_t m=512;CHECK(lsx_dsd_f64_transcode_finish(&t,output,&m)==SOX_DSD_NUMERIC_ERROR && m==0);}
  lsx_dsd_f64_transcode_destroy(&t);return 0;
}
int main(void)
{
  CHECK(sox_init()==SOX_SUCCESS);
  CHECK(!invalid_descriptor());CHECK(!late_encoder());CHECK(!transcode_failure(0));CHECK(!transcode_failure(1));
  CHECK(sox_quit()==SOX_SUCCESS);printf("checks=%u status=pass\n",checks);return 0;
}
