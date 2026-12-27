/* Physical file controls, through the real WavPack 5 library. */
#include <fcntl.h>
#include <unistd.h>
#include "../../../src/wavpack.c"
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
int main(void)
{
  unsigned rng=1;int failures=0;
  for(unsigned i=0;i<N;i++){rng=rng*1664525u+1013904223u;input[i]=(int32_t)(rng&0xffff0000u);}
  for(int k=0;k<5;k++){
    FILE *fp=tmpfile();sox_format_t ft;priv_t p;int rc,err;
    C(fp && !setvbuf(fp,NULL,_IONBF,0));init(&ft,&p,fp,'w');
    if(k==3){
      ft.signal.rate=0;
      rc=start_write(&ft);
      printf("invalid config rc=%d error=%d released=%d\n",rc,ft.sox_errno,p.codec==NULL);
      if(rc!=SOX_EOF || !ft.sox_errno || p.codec)++failures;
    }else{
      C(start_write(&ft)==SOX_SUCCESS);
      C(write_samples(&ft,input,k==1?512:N)==(size_t)(k==1?512:N));
      if(k==1) C(!replace(fp,"/dev/full",O_WRONLY));
      rc=stop_write(&ft);err=ft.sox_errno;
      printf("case=%d writer-close=%d error=%d released=%d\n",k,rc,err,p.codec==NULL);
      if(k==1){if(rc!=SOX_EOF || err!=ENOSPC || p.codec)++failures;}
      else{
        C(rc==SOX_SUCCESS && !err && !p.codec);
        C(!fseeko(fp,0,SEEK_SET));init(&ft,&p,fp,'r');
        C(start_read(&ft)==SOX_SUCCESS);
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
