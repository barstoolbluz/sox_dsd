/* Finite public decoder admission domain, requested front/adapter bytes only.
 * Include exact implementation for ABI sizes and the checked size helper.
 * No signal processing, time measurement, codec or whole-process RSS claim. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <inttypes.h>
#include <string.h>
#include "../../../src/dsd_decode.c"
#include "../../../src/dsd_public.c"
#define C(x) do { if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;} } while (0)

static uint64_t ceildiv(uint64_t a,uint64_t b) {return a/b+(a%b!=0);}
static uint64_t gcd64(uint64_t a,uint64_t b) {while(b){uint64_t t=a%b;a=b;b=t;}return a;}
/* Independent algebra in wide arithmetic, not a copy of the checked adder. */
static uint64_t edge(unsigned c,uint64_t h,uint64_t p,uint64_t t,uint64_t w)
{
  return 8*(c*(p+t)+w+h+8*UINT64_C(2048)+4+(t>w?t:w));
}
int main(void)
{
  static const unsigned native[] = {2822400,5644800,11289600,22579200,45158400};
  static const unsigned pcm[] = {44100,48000,88200,96000,176400,192000,352800,384000,705600,1411200};
  uint64_t max_peak=0,max_steady=0;
  unsigned rows=0;
  C(sizeof(double)==8 && sizeof(uint64_t)==8 && sizeof(size_t)==8);
  puts("native\tprofile\tpcm\tchannels\tpre_frames\tfront_base\tfront_peak\tfront_steady\tadapter_before_queue\tadapter_steady\tcombined_peak");
  for(size_t n=0;n<sizeof(native)/sizeof(*native);++n)
  for(unsigned prof=0;prof<2;++prof) {
    lsx_dsd_decode kind=prof?SOX_DSD_DECODE_WIDEBAND:SOX_DSD_DECODE_MASTERING;
    const lsx_dsd_frontend_profile *d=lsx_dsd_frontend_profile_find(native[n],kind);
    lsx_dsd_reconstruction *mono=NULL;
    C(d && lsx_dsd_reconstruction_create(native[n],kind,1,&mono)==SOX_DSD_OK);
    uint64_t D=native[n]/d->intermediate_hz,G=d->delay_native_frames;
    uint64_t h=64*ceildiv(native[n]/20,64);
    if(h>LSX_DSD_EDGE_MAX_HISTORY)h=LSX_DSD_EDGE_MAX_HISTORY;
    uint64_t t=G+3*D+64,w=ceildiv(2*G,D)*D,rings=0;
    for(unsigned j=0;j<mono->info.stages;++j)
      rings+=8*ceildiv(2*mono->info.taps[j],8);
    C(mono->hist_bits==h && mono->tail_len==t && mono->warm_len==w);
    for(size_t o=0;o<sizeof(pcm)/sizeof(*pcm);++o) {
      C(lsx_dsd_pcm_rate_supported(pcm[o]));
      uint64_t in=d->intermediate_hz,out=pcm[o],step=in/gcd64(in,out);
      uint64_t P=in==out?0:step*ceildiv(ceildiv(400*in,in<out?in:out),step);
      uint64_t p=P*D;
      /* Use fresh mono context for direct cross-check of real allocation stages. */
      lsx_dsd_reconstruction *probe=NULL;
      C(lsx_dsd_reconstruction_create(native[n],kind,1,&probe)==SOX_DSD_OK);
      for(unsigned c=1;c<=LSX_DSD_RECONSTRUCTION_MAX_CHANNELS;++c) {
        uint64_t old=edge(c,h,0,t,w),next=edge(c,h,p,t+p,w+p);
        size_t checked=0;
        C(edge_array_bytes(c,h,0,t,w,SIZE_MAX,&checked) && checked==old);
        checked=0;
        C(edge_array_bytes(c,h,p,t+p,w+p,SIZE_MAX,&checked) && checked==next);
        uint64_t fixed=sizeof(*mono)+63+8*c+c*d->stages*sizeof(stage_state)+8*c+8*c*rings+
                        8*(c+1)*(h/64+1)+8*c;
        uint64_t base=fixed+old,peak=base+(P?next:0),steady=fixed+(P?next:old);
        uint64_t before=sizeof(sox_dsd_decoder_t)+c*(sizeof(lsx_rate_f64_t*)+sizeof(double)+2*sizeof(unsigned)+sizeof(uint64_t));
        uint64_t adapter=before+8*DSD_QUEUE*(c+1);
        /* Queue allocations happen after replacement; they do not coexist
         * with old edge storage. SRC allocations do, but are excluded here. */
        uint64_t combined=peak+before>steady+adapter?peak+before:steady+adapter;
        if(c==1) {
          C(probe->info.allocated_bytes==base);
          if(P)C(lsx_dsd_reconstruction_set_edge_frames(probe,P,P)==SOX_DSD_OK);
          C(probe->info.allocated_bytes==steady);
        }
        if(combined>max_peak)max_peak=combined;
        if(steady+adapter>max_steady)max_steady=steady+adapter;
        printf("%u\t%u\t%u\t%u\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\n",
          native[n],prof,pcm[o],c,P,base,peak,steady,before,adapter,combined);
        ++rows;
      }
      lsx_dsd_reconstruction_destroy(probe);
    }
    lsx_dsd_reconstruction_destroy(mono);
  }
  C(rows==6400);
  fprintf(stderr,"PASS %u rows, 100 actual mono setup checks; max combined requested peak=%"PRIu64" steady=%"PRIu64" (excludes SRC and other process storage)\n",rows,max_peak,max_steady);
  return 0;
}
