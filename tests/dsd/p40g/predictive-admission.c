#define _GNU_SOURCE
#include "sox_i.h"
#include "dsd_f64.h"
#include "pcmdsd.h"
#include <omp.h>
#include <sched.h>
#include <stdatomic.h>
#include <inttypes.h>
static unsigned checks;
#define C(x) do{++checks;if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);exit(3);}}while(0)
static const lsx_pcmdsd *lanes[2];static int fault;static int active, fail_save_at;static unsigned target_step;
static atomic_int saves,restores,parallel_pumps,inject[2];
static cpu_set_t original;
static int split;
int __real_sched_getaffinity(pid_t,size_t,cpu_set_t*);
int __wrap_sched_getaffinity(pid_t pid,size_t n,cpu_set_t *mask){
 if(split && omp_in_parallel()){
  int selected=-1,lane=omp_get_thread_num();
  for(int c=0;c<CPU_SETSIZE;c++)if(CPU_ISSET(c,&original)&&lane--==0){selected=c;break;}
  if(selected<0)return -1;
  cpu_set_t one;CPU_ZERO(&one);CPU_SET(selected,&one);
  if(sched_setaffinity(0,sizeof(one),&one))return -1;
 }
 return __real_sched_getaffinity(pid,n,mask);
}
#ifdef SYNTHETIC_TOPOLOGY
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *p,const char *mode){
 int cpu,n=0;
 if(sscanf(p,"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list%n",&cpu,&n)==1&&n>0&&!p[n]){
  FILE*f=tmpfile();if(f){fprintf(f,"%d\n",cpu);rewind(f);}return f;
 }
 return __real_fopen(p,mode);
}
#endif
int __real_lsx_pcmdsd_predictive_save(const lsx_pcmdsd*,lsx_pcmdsd_predictive_checkpoint**,size_t);
int __wrap_lsx_pcmdsd_predictive_save(const lsx_pcmdsd*p,lsx_pcmdsd_predictive_checkpoint**s,size_t n){
 int i=atomic_fetch_add(&saves,1);if(fault==1&&i==fail_save_at)return 0;return __real_lsx_pcmdsd_predictive_save(p,s,n);
}
int __real_lsx_pcmdsd_predictive_restore(lsx_pcmdsd*,lsx_pcmdsd_predictive_checkpoint*);
int __wrap_lsx_pcmdsd_predictive_restore(lsx_pcmdsd*p,lsx_pcmdsd_predictive_checkpoint*s){
 atomic_fetch_add(&restores,1);return __real_lsx_pcmdsd_predictive_restore(p,s);
}
sox_dsd_status_t __real_lsx_pcmdsd_pump_packed(lsx_pcmdsd*,const double*,size_t*,uint8_t*,size_t*,int);
sox_dsd_status_t __wrap_lsx_pcmdsd_pump_packed(lsx_pcmdsd*p,const double*x,size_t*n,uint8_t*y,size_t*m,int finish){
 sox_dsd_status_t st=__real_lsx_pcmdsd_pump_packed(p,x,n,y,m,finish);
 if(omp_in_parallel())atomic_fetch_add(&parallel_pumps,1);
 if(!finish&&active&&fault>=2&&p==lanes[fault-2]&&atomic_fetch_add(&inject[fault-2],1)==0)return SOX_DSD_NUMERIC_ERROR;
 return st;
}
typedef struct {unsigned char bits[1048576];size_t n;unsigned char *state[2];size_t len[2];lsx_pcmdsd_report rep[2];} result;
static void append(result*r,sox_dsd_packed_block_t*b,size_t n){
 C(b->frames==n);if(!n)return;C(b->channels==2&&b->data&&b->bit_order==SOX_DSD_PACKED_MSB);
 C(r->n+2*n<=sizeof(r->bits));for(size_t i=0;i<n;i++)for(unsigned c=0;c<2;c++)r->bits[r->n++]=(b->data[c*b->channel_stride+i/8*b->byte_stride]>>(7-i%8))&1;
}
static result run(const char*id,int predictive,int mode){
 lsx_dsd_f64_encoder e;result r={0}; fault=mode;
 C(!sched_setaffinity(0,sizeof(original),&original));
 atomic_store(&saves,0);atomic_store(&restores,0);atomic_store(&parallel_pumps,0);atomic_store(&inject[0],0);atomic_store(&inject[1],0);
 C(lsx_dsd_f64_encode_init_selected(&e,44100,2822400,2,1.,1.,false,id,0)==SOX_DSD_OK);
 if(predictive)C(lsx_dsd_f64_enable_predictive(&e));
 for(unsigned c=0;c<2;c++)lanes[c]=lsx_dsd_f64_encode_channel(&e,c);
 double in[512]; for(unsigned i=0;i<512;i++)in[i]=((int)(i%15)-7)*0.001;
 uint64_t offset=0;int fail=0;unsigned step=0;
 active=0;fail_save_at=1;
 /* Offer 4 equal source generations, with bounded partial drains. */
 for(unsigned block=0;block<16&&!fail;block++){
  size_t at=0;
  while(at<256){
   size_t ni=256-at,no=512;sox_dsd_packed_block_t b;
   /* fault after first successful logical step, when there has been real team work */
   active=step==target_step;uint64_t before=e.encoded_frames,srcbefore=e.source_frames,prev_steps=e.predictive_steps;
   sox_dsd_status_t s=lsx_dsd_f64_encode_process_owned_packed(&e,in+2*at,&ni,offset,at,&b,&no);
   if(predictive&&mode==0&&e.predictive_steps>prev_steps){if(!target_step && before>0)target_step=step;printf("PROCESS_TEAM %s step=%u prior_bits=%"PRIu64"\n",id,step,before);}
   if(s==SOX_DSD_NUMERIC_ERROR&&mode>=2){C(active&&before>0&&r.n==2*before&&!ni&&!no&&!b.data&&!b.frames);C(e.source_frames==srcbefore&&e.encoded_frames==before);fail=1;
    no=512;C(lsx_dsd_f64_encode_finish_packed(&e,&b,&no)==s&&!no&&!b.data&&!b.frames);break;}
   C(s==SOX_DSD_NEED_INPUT||s==SOX_DSD_NEED_OUTPUT);C(ni||no);append(&r,&b,no);at+=ni;step++;
  }
  offset+=256;
 }
 active=0;
 if(predictive&&mode==0&&split)C(target_step>0);
 if(mode<2){C(!fail);for(;;){size_t no=512;sox_dsd_packed_block_t b;sox_dsd_status_t s=lsx_dsd_f64_encode_finish_packed(&e,&b,&no);C(s==SOX_DSD_DONE||s==SOX_DSD_NEED_OUTPUT);append(&r,&b,no);if(s==SOX_DSD_DONE)break;C(no);}C(r.n==524288);}
 else C(fail&&atomic_load(&inject[mode-2])==1);
 if(predictive&&!split){C(e.predictive_refusals==1&&!e.predictive&&!e.predictive_steps&&!atomic_load(&parallel_pumps));}
 else if(predictive){if(mode==1){C(e.predictive_refusals==1&&!e.predictive&&e.predictive_steps==1);}else{C(e.predictive_steps>0&&atomic_load(&parallel_pumps)>=2);C(e.predictive_restores==(unsigned)(mode==2));C(atomic_load(&restores)==(mode==2));}}
 for(unsigned c=0;c<2;c++){r.len[c]=lsx_pcmdsd_predictive_state_get(lanes[c],NULL,0);C(r.len[c]>0);r.state[c]=malloc(r.len[c]);C(r.state[c]);C(lsx_pcmdsd_predictive_state_get(lanes[c],r.state[c],r.len[c])==r.len[c]);C(lsx_pcmdsd_report_get(lanes[c],&r.rep[c])==SOX_DSD_OK);}
 printf("PASS %s pred=%d fault=%d steps=%"PRIu64" refusals=%"PRIu64" restores=%"PRIu64" team-pumps=%d bits=%zu\n",id,predictive,mode,e.predictive_steps,e.predictive_refusals,e.predictive_restores,atomic_load(&parallel_pumps),r.n);
 lsx_dsd_f64_encode_destroy(&e);return r;
}
int main(int argc,char **argv){C(argc==2);split=atoi(argv[1]);C(!__real_sched_getaffinity(0,sizeof(original),&original));C(CPU_COUNT(&original)==2);C(sox_init()==SOX_SUCCESS);sox_globals.use_threads=1;
 const char *ids[]={"encode.sdm7.v1.dsd64","encode.sdm12.v1.dsd64"};
 for(unsigned k=0;k<2;k++){target_step=0;for(int m=0;m<(split?4:1);m++){result a=run(ids[k],0,m),b=run(ids[k],1,m);C(a.n==b.n&&!memcmp(a.bits,b.bits,a.n));for(unsigned c=0;c<2;c++){C(a.len[c]==b.len[c]&&!memcmp(a.state[c],b.state[c],a.len[c]));C(a.rep[c].input_frames==b.rep[c].input_frames&&a.rep[c].committed_frames==b.rep[c].committed_frames&&a.rep[c].failure==b.rep[c].failure&&a.rep[c].peak==b.rep[c].peak);free(a.state[c]);free(b.state[c]);}}}
 C(sox_quit()==SOX_SUCCESS);printf("PASS %u assertions\n",checks);return 0;}
