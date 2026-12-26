/* Real native-precision ordinary serial coordinator, unrestricted local host.
 * Supply a separately labelled topology fixture (one core per permitted CPU),
 * since sandbox sysfs is absent. Real affinity and pthread lifetimes; no
 * fabricated worker result or cap. Not an actual physical-topology proof. */
#define _GNU_SOURCE
#include "sox_i.h"
#include "dsd_f64.h"
#include "pcmdsd.h"
#include "dsd_packed.h"
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static unsigned live,peak,created,joined,topology_hits;
static int real_topology;
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *path,const char *mode)
{
  unsigned cpu;int n=0;
  if(!real_topology && sscanf(path,"/sys/devices/system/cpu/cpu%u/topology/thread_siblings_list%n",&cpu,&n)==1 &&
     n>0 && path[n]==0){
    FILE *fp=tmpfile();if(!fp)abort();
    fprintf(fp,"%u\n",cpu);rewind(fp);++topology_hits;return fp;
  }
  return __real_fopen(path,mode);
}
int __real_pthread_create(pthread_t *,const pthread_attr_t *,void *(*)(void *),void *);
int __wrap_pthread_create(pthread_t *t,const pthread_attr_t *a,void *(*fn)(void *),void *x){
  int r=__real_pthread_create(t,a,fn,x);if(!r){++created;if(++live>peak)peak=live;}return r;
}
int __real_pthread_join(pthread_t,void **);
int __wrap_pthread_join(pthread_t t,void **r){
  int rc=__real_pthread_join(t,r);if(!rc){if(!live)abort();--live;++joined;}return rc;
}
enum {CHANNELS=4, FRAMES=5000};
int main(int argc,char **argv)
{
  int packed=0;
  C(argc>=2 && argc<=4);
  for(int i=2;i<argc;++i){
    if(!strcmp(argv[i],"packed"))packed=1;
    else if(!strcmp(argv[i],"real-topology"))real_topology=1;
    else C(0);
  }
  printf("topology=%s\n",real_topology?"host sysfs":"fixture (not physical-core proof)");
  FILE *f=fopen(argv[1],"wb");C(f);
  lsx_dsd_f64_encoder e;double x[CHANNELS*FRAMES];
  sox_sample_t out[CHANNELS*LSX_DSD_F64_ENCODE_OUTPUT];
  for(unsigned n=0;n<FRAMES;++n)for(unsigned c=0;c<CHANNELS;++c)
    x[n*CHANNELS+c]=(double)((int)((n*13+c*17)%31)-15)*.0005;
  C(lsx_dsd_f64_encode_init_selected(&e,88200,2822400,CHANNELS,.5,1.,false,
    "encode.sdm7.v1.dsd64",3)==SOX_DSD_OK);
  size_t used=0,produced=0,generation=0,remaining=0;
  sox_dsd_packed_block_t block;
  while(used<FRAMES){
    size_t in=FRAMES-used,n=LSX_DSD_F64_ENCODE_OUTPUT;
    sox_dsd_status_t s;
    if(packed){
      if(!remaining){generation=used;remaining=min(in,(size_t)LSX_DSD_F64_ENCODE_INPUT);}
      in=remaining;
      s=lsx_dsd_f64_encode_process_owned_packed(&e,x+used*CHANNELS,&in,generation,
          used-generation,&block,&n);
      C(in<=remaining);remaining-=in;
      if(n){C(lsx_dsd_packed_validate(&block) && block.frames==n && block.channels==CHANNELS);
        for(size_t i=0;i<n;++i)for(unsigned c=0;c<CHANNELS;++c)
          out[i*CHANNELS+c]=lsx_dsd_packed_bit(&block,i,c)?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;}
    }else s=lsx_dsd_f64_encode_process(&e,x+used*CHANNELS,&in,out,&n);
    C(s==SOX_DSD_NEED_INPUT || s==SOX_DSD_NEED_OUTPUT);C(in||n);
    C(fwrite(out,sizeof(*out)*CHANNELS,n,f)==n);used+=in;produced+=n;
  }
  C(peak>0);
  printf("before finish: created=%u peak=%u\n",created,peak);
  for(;;){
    size_t n=LSX_DSD_F64_ENCODE_OUTPUT;
    sox_dsd_status_t s=packed?lsx_dsd_f64_encode_finish_packed(&e,&block,&n):lsx_dsd_f64_encode_finish(&e,out,&n);
    if(packed && n){C(lsx_dsd_packed_validate(&block) && block.frames==n && block.channels==CHANNELS);
      for(size_t i=0;i<n;++i)for(unsigned c=0;c<CHANNELS;++c)
        out[i*CHANNELS+c]=lsx_dsd_packed_bit(&block,i,c)?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;}
    C(s==SOX_DSD_DONE || s==SOX_DSD_NEED_OUTPUT);
    C(fwrite(out,sizeof(*out)*CHANNELS,n,f)==n);produced+=n;
    if(s==SOX_DSD_DONE)break;
    C(n);
  }
  C(produced==FRAMES*32);C(!fclose(f));
  for(unsigned c=0;c<CHANNELS;++c){
    lsx_pcmdsd_report r;
    C(lsx_pcmdsd_report_get(e.channel[c],&r)==SOX_DSD_OK);
    printf("lane=%u request=%u min=%u max=%u calls=%llu\n",c,r.sdm7_workers_requested,
      r.sdm7_workers_min,r.sdm7_workers_max,(unsigned long long)r.sdm7_worker_calls);
    C(r.sdm7_workers_requested==3 && r.sdm7_worker_calls>=2 && r.sdm7_workers_max>0);
  }
  lsx_dsd_f64_encode_destroy(&e);
  printf("created=%u peak=%u joined=%u live=%u frames=%zu\n",created,peak,joined,live,produced);
  C(!live && created==joined && peak>0 && (real_topology?topology_hits==0:topology_hits>0));
  if(peak>3 || created>3){fprintf(stderr,"FAIL serial lanes each retain a separate pool\n");return 1;}
  return 0;
}
