/* Physical file controls, through the real WavPack 5 library. */
#include <fcntl.h>
#include <unistd.h>
#ifndef P55_WAVPACK_SOURCE
#define P55_WAVPACK_SOURCE "../../../src/wavpack.c"
#endif
#include P55_WAVPACK_SOURCE
#define C(x) do{if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
#define N 262144
static sox_sample_t input[N];
static void init(sox_format_t *ft,priv_t *p,FILE *fp,char mode)
{
  memset(ft,0,sizeof(*ft));memset(p,0,sizeof(*p));
  ft->fp=fp;ft->priv=p;ft->mode=mode;ft->filename=(char*)"wavpack-physical";
  ft->signal.rate=48000;ft->signal.channels=1;ft->signal.length=N;
  ft->encoding.bits_per_sample=16;ft->seekable=1;
}
static int replace(FILE *fp,const char *path,int mode)
{
  int fd=open(path,mode);if(fd<0)return -1;
  int rc=dup2(fd,fileno(fp));close(fd);return rc<0?-1:0;
}
/* Replace the descriptor only during the first real flush; later calls
 * would have a usable file again. No fake library return status. */
static FILE *fault_stream;
static unsigned flush_calls;
static int fail_header_seek;
static FILE *restore_stream;
int __real_fseek(FILE *,long,int);
int __wrap_fseek(FILE *fp,long off,int whence)
{
  if(fp==restore_stream){
    int q[2];restore_stream=NULL;
    if(pipe(q)||close(q[1])||dup2(q[0],fileno(fp))<0||close(q[0]))abort();
  }
  return __real_fseek(fp,off,whence);
}
int __real_WavpackFlushSamples(WavpackContext *);
int __wrap_WavpackFlushSamples(WavpackContext *codec)
{
  if(!fault_stream)return __real_WavpackFlushSamples(codec);
  ++flush_calls;
  if(flush_calls!=1)return __real_WavpackFlushSamples(codec);
  if(fail_header_seek){
    int rc=__real_WavpackFlushSamples(codec),q[2];
    if(!rc || pipe(q) || close(q[1]) || dup2(q[0],fileno(fault_stream))<0 || close(q[0]))abort();
    return rc;
  }
  int saved=dup(fileno(fault_stream));
  if(saved<0 || replace(fault_stream,"/dev/full",O_WRONLY))abort();
  int rc=__real_WavpackFlushSamples(codec);
  if(rc || dup2(saved,fileno(fault_stream))<0 || close(saved))abort();
  return rc;
}
int main(void)
{
  unsigned rng=1;int failures=0;
  for(unsigned i=0;i<N;i++){rng=rng*1664525u+1013904223u;input[i]=(int32_t)(rng&0xffff0000u);}
  for(int k=0;k<10;k++){
    FILE *fp=tmpfile();sox_format_t ft;priv_t p;int rc,err;
    C(fp && !setvbuf(fp,NULL,_IONBF,0));init(&ft,&p,fp,'w');
    if(k==3){
      ft.signal.rate=0;
      rc=start_write(&ft);
      printf("invalid config rc=%d error=%d released=%d\n",rc,ft.sox_errno,p.codec==NULL);
      if(rc!=SOX_EOF || !ft.sox_errno || p.codec)++failures;
    }else{
      if(k>=7)ft.signal.length=0;
      C(start_write(&ft)==SOX_SUCCESS);
      if(k==6){
        C(!replace(fp,"/dev/full",O_WRONLY));
        C(write_samples(&ft,input,N)==0 && ft.sox_errno==ENOSPC);
        C(!replace(fp,"/dev/null",O_RDONLY));
      }else C(write_samples(&ft,input,(k==1||k==5)?512:N)==(size_t)((k==1||k==5)?512:N));
      if(k==1) C(!replace(fp,"/dev/full",O_WRONLY));
      if(k==5||k==8){fault_stream=fp;flush_calls=0;fail_header_seek=k==8;}
      if(k==9)restore_stream=fp;
      rc=stop_write(&ft);err=ft.sox_errno;
      if(k==5||k==8){
        printf("first-only flush calls=%u\n",flush_calls);
        if(flush_calls!=1)++failures;
        fault_stream=NULL;
      }
      printf("case=%d writer-close=%d error=%d released=%d\n",k,rc,err,p.codec==NULL);
      if(k==8||k==9){if(rc!=SOX_EOF || err!=ESPIPE || p.codec)++failures;}
      else if(k==1||k==5||k==6){if(rc!=SOX_EOF || err!=ENOSPC || p.codec)++failures;}
      else{
        C(rc==SOX_SUCCESS && !err && !p.codec);
        C(!fseeko(fp,0,SEEK_SET));init(&ft,&p,fp,'r');
        C(start_read(&ft)==SOX_SUCCESS);
        if(k==7) C(ft.signal.length==N);
        sox_sample_t buf[1024];size_t n,total=0;
        C(read_samples(&ft,buf,1024)==1024);total=1024;
        if(k==2) C(!replace(fp,"/dev/null",O_WRONLY));
        if(k==4){
          int q[2];C(!pipe(q)&&!close(q[1])&&dup2(q[0],fileno(fp))>=0&&!close(q[0]));
          int sr=seek(&ft,N-1024);
          printf("physical seek rc=%d error=%d\n",sr,ft.sox_errno);
          C(sr==SOX_EOF && ft.sox_errno==ESPIPE);
        }
        while(k!=4 && (n=read_samples(&ft,buf,1024))){if(k==0)C(!memcmp(buf,input+total,n*sizeof(*buf)));total+=n;C(total<=N);}
        rc=stop_read(&ft);
        printf("case=%d samples=%zu reader-close=%d error=%d released=%d\n",k,total,rc,ft.sox_errno,p.codec==NULL);
        if(k==2){if(total>=N || rc!=SOX_EOF || ft.sox_errno!=EBADF || p.codec)++failures;}
        else if(k==4){if(rc!=SOX_EOF || ft.sox_errno!=ESPIPE || p.codec)++failures;}
        else if(total!=N || rc!=SOX_SUCCESS || ft.sox_errno || p.codec)++failures;
      }
    }
    C(!fclose(fp));
  }
  return failures?1:0;
}
