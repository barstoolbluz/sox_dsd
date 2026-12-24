#include "sox_i.h"
#include "rate_internal.h"
#include "dsd_f64.h"
#include "dsd.h"
#include <errno.h>
#include <inttypes.h>
static unsigned long serial,fail_at;static int active,hit;
void *__real_realloc(void*,size_t);
void *__wrap_realloc(void*p,size_t n)
{
 if(active){++serial;if(serial==fail_at){hit=1;fprintf(stderr,"INJECT %lu bytes=%zu\n",serial,n);errno=ENOMEM;return NULL;}}
 return __real_realloc(p,n);
}
#define C(x) do{if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);return 3;}}while(0)
static uint64_t hash=UINT64_C(14695981039346656037);
static void digest(const void*p,size_t n){const unsigned char*s=p;for(size_t i=0;i<n;i++)hash=(hash^s[i])*UINT64_C(1099511628211);}
int main(int argc,char **argv)
{
 C(argc==6||argc==7);int late=argc==7;uint32_t src=(uint32_t)strtoul(argv[1],NULL,10),dst=(uint32_t)strtoul(argv[2],NULL,10);
 size_t frames=(size_t)strtoul(argv[3],NULL,10);int mode=atoi(argv[4]);fail_at=strtoul(argv[5],NULL,10);
 C(frames<=8192);C(sox_init()==SOX_SUCCESS);
 double in[16384],out[511];for(size_t i=0;i<2*frames;i++)in[i]=((int)(i%23)-11)*0.001;
 size_t at=0,calls=0;uint64_t published=0,expected=0;C(lsx_dsd_count_convert(frames,src,dst,&expected));
 int failure=0,phase=0;
 if(mode<2){
  lsx_rate_f64_config cfg={src,dst,180.,95.,50};lsx_rate_f64_t*p=NULL;
  C((mode?lsx_rate_f64_create_paced(&cfg,&p):lsx_rate_f64_create(&cfg,&p))==SOX_DSD_OK);
  active=!late;
  while(at<frames){
   size_t ni=frames-at,no=511;sox_dsd_status_t st=lsx_rate_f64_process(p,in+at,&ni,out,&no);++calls;
   if(st==SOX_DSD_NUMERIC_ERROR){C(!ni&&!no&&hit);failure=1;break;}
   C(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);C(ni||no);at+=ni;published+=no;digest(out,no*sizeof(double));if(late&&published)active=1;
  }
  if(!failure){phase=1;for(;;){
   size_t no=511;sox_dsd_status_t st=lsx_rate_f64_finish(p,expected,out,&no);++calls;
   if(st==SOX_DSD_NUMERIC_ERROR){C(!no&&hit);failure=1;break;}
   C(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);published+=no;digest(out,no*sizeof(double));if(late&&published)active=1;if(st==SOX_DSD_DONE)break;C(no);
  }}
  if(failure){size_t ni=1,no=511;C(lsx_rate_f64_process(p,in,&ni,out,&no)==SOX_DSD_NUMERIC_ERROR&&!ni&&!no);
   no=511;C(lsx_rate_f64_finish(p,expected,out,&no)==SOX_DSD_NUMERIC_ERROR&&!no);}
  active=0;lsx_rate_f64_destroy(p);
 }else{
  lsx_dsd_f64_encoder e;C(src==44101&&dst==2822400);
  C(lsx_dsd_f64_encode_init_selected(&e,src,dst,2,1.,1.,false,"encode.mastering.v3.dsd64",0)==SOX_DSD_OK);
  active=!late;
  while(at<frames){
   size_t offset=at%256,ni=min(frames-at,256-offset),no=127;sox_dsd_packed_block_t b;sox_dsd_status_t st=lsx_dsd_f64_encode_process_owned_packed(&e,in+2*at,&ni,at-offset,offset,&b,&no);++calls;
   if(st==SOX_DSD_NUMERIC_ERROR){C(!ni&&!no&&!b.data&&!b.frames&&hit);failure=1;break;}
   C(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);C(ni||no);at+=ni;published+=no;if(late&&published)active=1;
  }
  if(!failure){phase=1;for(;;){
   size_t no=127;sox_dsd_packed_block_t b;sox_dsd_status_t st=lsx_dsd_f64_encode_finish_packed(&e,&b,&no);++calls;
   if(st==SOX_DSD_NUMERIC_ERROR){C(!no&&!b.data&&!b.frames&&hit);failure=1;break;}
   C(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);published+=no;if(late&&published)active=1;if(st==SOX_DSD_DONE)break;C(no);
  }}
  C(e.encoded_frames==published && e.source_frames==at);
  if(failure){size_t no=127;sox_dsd_packed_block_t b;C(lsx_dsd_f64_encode_finish_packed(&e,&b,&no)==SOX_DSD_NUMERIC_ERROR&&!no&&!b.data&&!b.frames);}
  active=0;lsx_dsd_f64_encode_destroy(&e);
 }
 C(sox_quit()==SOX_SUCCESS);C(fail_at?failure&&hit&&(!late||published>0):!failure&&published==expected&&at==frames);
 printf("PASS %u %u %zu %d fail_at=%lu requests=%lu phase=%d calls=%zu accepted=%zu published=%"PRIu64" hash=%016"PRIx64"\n",src,dst,frames,mode,fail_at,serial,phase,calls,at,published,hash);
 return 0;
}
