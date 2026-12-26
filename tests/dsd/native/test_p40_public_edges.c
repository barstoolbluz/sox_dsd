/* Public decoder edge exercise (ported from R7 P40B) across all supported
 * native rates, two output clocks, both level policies and packed/expanded
 * streaming, with the default FIR tier of each rate (lut at DSD64/128).
 * Channels: exact periodic idle and a nonperiodic deterministic signal.
 * "candidate" also checks that the idle channel decodes to zero;
 * verify_p40_public_edges.py compares receipts of two builds. */
#include "sox_dsd.h"
#include "dsd.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"P40 public line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static unsigned pattern(size_t i,unsigned c){
  uint32_t x=(uint32_t)i*UINT32_C(1664525)+UINT32_C(1013904223);
  if(!c)return (0x4bu>>(i&7))&1u;
  x^=x>>13;x*=UINT32_C(2246822519);return (x>>19)&1u;
}
static double *decode(uint32_t hz,uint32_t dst,unsigned profile,unsigned level,size_t n,
    size_t expected,unsigned packed_mode)
{
  sox_dsd_decoder_t *d=NULL;
  sox_dsd_decode_options_t opt;
  sox_dsd_packed_block_t b;
  sox_dsd_report_t rep={0};
  size_t bytes=(n+12)/8*2;
  unsigned char *data=calloc(bytes?bytes:1,1);
  sox_sample_t *v=malloc((n?n:1)*2*sizeof(*v));
  double *out=calloc((expected+1)*2,sizeof(*out));
  size_t used=0,made=0,j=0;CHECK(data&&v&&out);
  sox_dsd_decode_options_init_extended(&opt);
  opt.native_hz=hz;opt.output_hz=dst;opt.channels=2;opt.profile=(sox_dsd_decode_profile_t)profile;
  opt.level=(sox_dsd_decode_level_t)level;
  CHECK(sox_dsd_decoder_create(&opt,&d)==SOX_DSD_OK);
  sox_dsd_packed_block_init(&b);b.data=data;b.bytes=bytes;b.frames=n;b.channels=2;
  b.bit_offset=5;b.last_valid_bits=(n+4)%8+1;b.channel_stride=1;b.byte_stride=2;
  b.bit_order=packed_mode==1?SOX_DSD_PACKED_LSB:SOX_DSD_PACKED_MSB;
  for(size_t i=0;i<n;i++)for(unsigned c=0;c<2;c++){
    unsigned bit=pattern(i,c);size_t p=i+5;
    v[2*i+c]=bit?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    if(bit)data[p/8*2+c]|=(unsigned char)(1u<<(packed_mode==1?p%8:7-p%8));
  }
  while(used<n){
    size_t in=n-used,cap=expected+1-made;sox_dsd_status_t st;
    if(packed_mode){size_t q=1+(j*131)%8191;if(in>q)in=q;if(cap>1+j%31)cap=1+j%31;}
    if(packed_mode)st=sox_dsd_decoder_process_packed(d,&b,used,&in,out+2*made,&cap);
    else st=sox_dsd_decoder_process(d,v+2*used,&in,out+2*made,&cap);
    CHECK(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);CHECK(in||cap);
    CHECK(in<=n-used&&cap<=expected-made);used+=in;made+=cap;j++;
  }
  do{
    size_t cap=packed_mode?1:expected+1-made;
    sox_dsd_status_t st=sox_dsd_decoder_finish(d,out+2*made,&cap);
    CHECK(cap<=expected-made);made+=cap;
    if(st==SOX_DSD_DONE)break;
    CHECK(st==SOX_DSD_NEED_OUTPUT&&cap);
  }while(1);
  CHECK(made==expected);rep.size=sizeof(rep);rep.version=1;
  CHECK(sox_dsd_decoder_report(d,&rep)==SOX_DSD_OK);
  CHECK(rep.native_frames==n&&rep.output_frames==expected&&rep.status==SOX_DSD_DONE);
  for(size_t k=0;k<made*2;k++)CHECK(isfinite(out[k]));
  {size_t cap=1;CHECK(sox_dsd_decoder_finish(d,out+2*made,&cap)==SOX_DSD_DONE&&!cap);}
  sox_dsd_decoder_destroy(d);free(v);free(data);return out;
}
int main(int argc,char **argv)
{
  const uint32_t rates[]={2822400,5644800,11289600,22579200,45158400};
  unsigned cases=0;int cand=argc==2&&!strcmp(argv[1],"candidate");
  CHECK(argc==2&&(cand||!strcmp(argv[1],"baseline")));
  for(unsigned r=0;r<5;r++)for(unsigned p=0;p<2;p++)for(unsigned level=0;level<2;level++){
    const lsx_dsd_frontend_profile *f=lsx_dsd_frontend_profile_find(rates[r],(lsx_dsd_decode)p);
    CHECK(f);
    for(unsigned clock=0;clock<2;clock++)for(unsigned length=0;length<3;length++){
      uint32_t dst=clock?f->intermediate_hz:48000;
      /* Public output-rate contract may reject intermediate clocks above
       * the qualified PCM endpoint region. Skip only that declared clock. */
      if(!lsx_dsd_pcm_rate_supported(dst))continue;
      size_t n=length==0?63:length==1?65:rates[r]/50;
      size_t expected=(size_t)(((uint64_t)n*dst+rates[r]/2)/rates[r]);
      double *a=decode(rates[r],dst,p,level,n,expected,0);
      for(unsigned k=1;k<=2;k++){
        double *b=decode(rates[r],dst,p,level,n,expected,k);
        CHECK(!memcmp(a,b,2*expected*sizeof(*a)));free(b);
      }
      for(unsigned c=0;c<2;c++){
        printf("%u\t%u\t%u\t%u\t%zu\t%u",rates[r],dst,p,level,n,c);
        for(size_t i=0;i<expected;i++){
          if(cand&&c==0&&n>=64)CHECK(fabs(a[2*i+c])<=1e-12);
          printf("\t%a",a[2*i+c]);
        }
        putchar('\n');
      }
      cases++;free(a);
    }
  }
  fprintf(stderr,"PASS %u public cases, 3 schedules each\n",cases);
  return 0;
}
