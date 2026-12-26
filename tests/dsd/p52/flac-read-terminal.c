/* A physical read/seek fault after admission must survive codec cleanup.
 * Real libFLAC; wrapping observes deletion and injects an actual pipe at seek. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include "../../../src/flac.c"
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
enum {N=262144};
static sox_sample_t samples[N];
static unsigned deleted, seek_hits;
static int seek_fault;
void __real_FLAC__stream_decoder_delete(FLAC__StreamDecoder *);
void __wrap_FLAC__stream_decoder_delete(FLAC__StreamDecoder *p)
{++deleted;__real_FLAC__stream_decoder_delete(p);}
int __real_lsx_seeki(sox_format_t *,off_t,int);
int __wrap_lsx_seeki(sox_format_t *ft,off_t off,int why)
{
  if(seek_fault) {
    int f[2];
    if(pipe(f)||close(f[1])||dup2(f[0],fileno(ft->fp))<0||close(f[0]))abort();
    seek_fault=0;++seek_hits;
  }
  return __real_lsx_seeki(ft,off,why);
}
static void init(sox_format_t *ft,priv_t *p,FILE *fp,char mode)
{
  memset(ft,0,sizeof(*ft));memset(p,0,sizeof(*p));
  ft->fp=fp;ft->priv=p;ft->mode=mode;ft->seekable=1;ft->filename=(char*)"physical-read-terminal";
  ft->signal.rate=48000;ft->signal.channels=1;ft->signal.length=N;
  ft->encoding.bits_per_sample=16;ft->encoding.compression=0;
}
int main(void)
{
  uint32_t rng=1;int failures=0;
  for(unsigned j=0;j<N;++j){rng=rng*1664525u+1013904223u;samples[j]=(int32_t)(rng&0xffff0000u);}
  for(unsigned k=0;k<4;++k){
    sox_format_t ft;priv_t p;sox_sample_t buf[1024];size_t total=0,n;
    FILE *fp=tmpfile();C(fp && !setvbuf(fp,NULL,_IONBF,0));
    init(&ft,&p,fp,'w');C(start_write(&ft)==SOX_SUCCESS);
    C(write_samples(&ft,samples,N)==N && stop_write(&ft)==SOX_SUCCESS);
    C(!fseeko(fp,0,SEEK_SET));init(&ft,&p,fp,'r');C(start_read(&ft)==SOX_SUCCESS);
    C(read_samples(&ft,buf,1024)==1024 && !memcmp(buf,samples,sizeof(buf)));total=1024;
    int expected=0;
    if(k==0){while((n=read_samples(&ft,buf,1024))){C(total+n<=N && !memcmp(buf,samples+total,n*sizeof(*buf)));total+=n;}C(total==N && !ft.sox_errno);}
    if(k==2){
      int fd=open("/dev/null",O_WRONLY);C(fd>=0 && dup2(fd,fileno(fp))>=0 && !close(fd));
      while((n=read_samples(&ft,buf,1024))){C(total+n<=N);total+=n;}
      C(total<N && ft.sox_errno==EBADF);expected=EBADF;
    }
    if(k==3){
      C(seek(&ft,N-1024)==SOX_SUCCESS);seek_fault=1;
      C(read_samples(&ft,buf,1024)==0 && seek_hits==1 && ft.sox_errno==ESPIPE);expected=ESPIPE;
    }
    int st=stop_read(&ft);
    printf("case=%u close=%d errno=%d deletes=%u\n",k,st,ft.sox_errno,deleted);
    C(deleted==k+1 && !p.leftover_buf && !p.native_scratch && !fclose(fp));
    if(st!=(expected?SOX_EOF:SOX_SUCCESS) || ft.sox_errno!=expected)++failures;
  }
  return failures?1:0;
}
