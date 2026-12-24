#define _GNU_SOURCE
#include "sox_i.h"
#include "dsd_f64.h"
#include <omp.h>
#include <sched.h>
#include <inttypes.h>
static cpu_set_t original;
static int split;
static size_t published, consumed;
static bool publish(void *opaque,const sox_dsd_packed_block_t *b,size_t n,size_t used)
{(void)opaque;if(b->frames==n){published+=n;consumed+=used;}return true;}
int __real_sched_getaffinity(pid_t,size_t,cpu_set_t*);
int __wrap_sched_getaffinity(pid_t pid,size_t n,cpu_set_t *mask)
{
 if(split&&omp_in_parallel()){
  int lane=omp_get_thread_num(),selected=-1;
  for(int c=0;c<CPU_SETSIZE;c++)if(CPU_ISSET(c,&original)&&lane--==0){selected=c;break;}
  if(selected<0)return -1;
  cpu_set_t one;CPU_ZERO(&one);CPU_SET(selected,&one);
  if(sched_setaffinity(0,sizeof(one),&one))return -1;
 }
 return __real_sched_getaffinity(pid,n,mask);
}
#ifdef SYNTHETIC_TOPOLOGY
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *p,const char *mode)
{
 int cpu,n=0;
 if(sscanf(p,"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list%n",&cpu,&n)==1&&n>0&&!p[n]){
  FILE*f=tmpfile();if(f){fprintf(f,"%d\n",cpu);rewind(f);}return f;
 }
 return __real_fopen(p,mode);
}
#endif
int main(int argc,char **argv)
{
 if(argc!=2||sox_init()!=SOX_SUCCESS)return 2;
 split=atoi(argv[1]);
 if(__real_sched_getaffinity(0,sizeof(original),&original)||CPU_COUNT(&original)!=2)return 2;
 lsx_dsd_f64_encoder e;
 sox_globals.use_threads=1;
 if(lsx_dsd_f64_encode_init_selected(&e,44100,2822400,2,.5,1.,false,"encode.mastering.v3.dsd64",0)!=SOX_DSD_OK||!lsx_dsd_f64_enable_fast_batch(&e))return 2;
 double in[512]={0};size_t n=256;sox_dsd_status_t error=SOX_DSD_OK;
 lsx_dsd_f64_batch_result st=lsx_dsd_f64_encode_batch(&e,in,&n,0,0,publish,NULL,&error);
 printf("split=%d batch-result=%d frames=%zu consumed=%zu published=%zu calls=%" PRIu64 "\n",split,st,n,consumed,published,e.batch_calls);
 int pass=split?(st==LSX_DSD_BATCH_PROGRESS&&e.batch_calls==1):(st==LSX_DSD_BATCH_DECLINED&&!e.batch_calls&&!e.source_frames&&!e.encoded_frames&&!consumed&&!published&&!e.fast_batch&&n==256);
 lsx_dsd_f64_encode_destroy(&e);sox_quit();return !pass;
}
