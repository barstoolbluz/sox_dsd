/* Actual legacy pcmdsd flow/drain callbacks, in the scheduler's serial
 * channel order. The fixture substitutes absent topology sysfs only;
 * worker creation, affinity and all codec/DSP functions remain real. */
#define _GNU_SOURCE
#include "sox_i.h"
#include "pcmdsd.h"
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static unsigned live,peak,created,joined,hits,close_hits;
static int real_topology;
static FILE *fault_fp;
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *path,const char *mode)
{
  unsigned cpu;int n=0;
  if(!real_topology && sscanf(path,"/sys/devices/system/cpu/cpu%u/topology/thread_siblings_list%n",&cpu,&n)==1 && n>0 && path[n]==0){
    FILE *fp=tmpfile();if(!fp)abort();fprintf(fp,"%u\n",cpu);rewind(fp);++hits;return fp;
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
/* Real checked close after EBADF injection. No fabricated helper result. */
int __real_fclose(FILE *);
int __wrap_fclose(FILE *fp)
{
  if(fp==fault_fp){if(close(fileno(fp)))abort();fault_fp=NULL;++close_hits;}
  return __real_fclose(fp);
}
static void init(sox_effect_t *e,lsx_pcmdsd_private *p,unsigned c,unsigned lanes,int scan)
{
  memset(e,0,sizeof(*e));memset(p,0,sizeof(*p));e->priv=p;
  e->flow=c;e->flows=lanes;e->in_signal.rate=88200;e->in_signal.channels=lanes;
  p->options.rate_hz=2822400;p->options.reference=LSX_DSD_REF_PCM;
  p->options.encode=scan?LSX_DSD_ENCODE_MASTERING:LSX_DSD_ENCODE_SDM7;
  p->options.sdm7_workers=3;p->options.clip=LSX_DSD_CLIP_ERROR;
  p->options.headroom=scan?LSX_DSD_HEADROOM_AUTO:LSX_DSD_HEADROOM_NONE;
}
enum {LANES=4,FRAMES=5000,BLOCK=512};
static int pool(const char *path)
{
  sox_effect_t e[LANES];lsx_pcmdsd_private p[LANES];
  sox_sample_t in[LANES][FRAMES],out[LANES][BLOCK];
  FILE *f=fopen(path,"wb");C(f);
  for(unsigned c=0;c<LANES;++c){
    init(e+c,p+c,c,LANES,0);C(lsx_pcmdsd_start(e+c)==SOX_SUCCESS);
    for(unsigned i=0;i<FRAMES;++i)in[c][i]=((int)((i*13+c*17)%31)-15)*1000000;
  }
  size_t used=0,produced=0;
  while(used<FRAMES){
    size_t count=0,made=0;
    for(unsigned c=0;c<LANES;++c){
      size_t n=FRAMES-used,m=BLOCK;C(lsx_pcmdsd_flow(e+c,in[c]+used,out[c],&n,&m)==SOX_SUCCESS);
      if(c)C(count==n && made==m);count=n;made=m;
    }
    C(count||made);used+=count;produced+=made;
    for(size_t i=0;i<made;++i)for(unsigned c=0;c<LANES;++c)C(fwrite(&out[c][i],sizeof(sox_sample_t),1,f)==1);
  }
  C(peak>0);
  for(;;){
    size_t made=0;int status=0;
    for(unsigned c=0;c<LANES;++c){size_t m=BLOCK;int a=lsx_pcmdsd_drain(e+c,out[c],&m);
      C(a==SOX_SUCCESS || a==SOX_EOF);if(c)C(made==m && status==a);made=m;status=a;}
    produced+=made;for(size_t i=0;i<made;++i)for(unsigned c=0;c<LANES;++c)C(fwrite(&out[c][i],sizeof(sox_sample_t),1,f)==1);
    if(status==SOX_EOF)break;C(made);
  }
  C(produced==FRAMES*32 && !fclose(f));
  for(unsigned c=0;c<LANES;++c){lsx_pcmdsd_report r;C(lsx_pcmdsd_report_get(p[c].encoder,&r)==SOX_DSD_OK);
    printf("lane=%u request=%u min=%u max=%u calls=%llu\n",c,r.sdm7_workers_requested,r.sdm7_workers_min,r.sdm7_workers_max,(unsigned long long)r.sdm7_worker_calls);
    C(r.sdm7_workers_requested==3 && r.sdm7_worker_calls>=2 && r.sdm7_workers_max>0);
    C(lsx_pcmdsd_stop(e+c)==SOX_SUCCESS);}
  printf("created=%u peak=%u joined=%u live=%u frames=%zu\n",created,peak,joined,live,produced);
  C(!live && created==joined && (real_topology?!hits:hits>0));
  return peak>3 || created>3?1:0;
}
static int spool(int fault)
{
  sox_effect_t e;lsx_pcmdsd_private p;
  sox_sample_t in[513]={0},out[BLOCK];size_t ni=513,no=BLOCK,produced=0;
  init(&e,&p,0,1,1);C(lsx_pcmdsd_start(&e)==SOX_SUCCESS);
  C(lsx_pcmdsd_flow(&e,in,out,&ni,&no)==SOX_SUCCESS && ni==513 && no==0);
  C(!fflush(p.scan_file));
  if(fault==1)C(!ftruncate(fileno(p.scan_file),512*sizeof(sox_sample_t)));
  if(fault==2){C(!fseek(p.scan_file,0,SEEK_END));C(fputc(0,p.scan_file)!=EOF);C(!fflush(p.scan_file));}
  if(fault==3)fault_fp=p.scan_file;
  int status;
  do {no=BLOCK;status=lsx_pcmdsd_drain(&e,out,&no);produced+=no;
      C(status==LSX_EFF_FATAL || status==SOX_SUCCESS || status==SOX_EOF);
      if(status==SOX_SUCCESS)C(no);
  }while(status==SOX_SUCCESS);
  printf("fault=%d status=%d frames=%zu close_hits=%u\n",fault,status,produced,close_hits);
  int ok=fault?status==LSX_EFF_FATAL:status==SOX_EOF && produced==513*32;
  if(status==LSX_EFF_FATAL){no=BLOCK;C(lsx_pcmdsd_drain(&e,out,&no)==LSX_EFF_FATAL && !no);}
  C(lsx_pcmdsd_stop(&e)==SOX_SUCCESS);
  if(fault==3){printf("post-stop close_hits=%u\n",close_hits);C(close_hits==1);}
  return ok?0:1;
}
int main(int argc,char **argv)
{
  C(argc==3 || argc==4);if(argc==4){C(!strcmp(argv[3],"real-topology"));real_topology=1;}
  sox_globals.use_threads=sox_false;
  if(!strcmp(argv[1],"pool"))return pool(argv[2]);
  if(!strcmp(argv[1],"spool"))return spool(atoi(argv[2]));
  return 2;
}
