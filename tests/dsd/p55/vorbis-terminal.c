/* Physical file error controls using the real libvorbis and libogg.
 * The format callbacks belong to this source checkout. */
#include <fcntl.h>
#include <unistd.h>
#ifndef P55_VORBIS_SOURCE
#define P55_VORBIS_SOURCE "../../../src/vorbis.c"
#endif
#include P55_VORBIS_SOURCE
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
#define N 262144
static sox_sample_t input[N];
static void init(sox_format_t *ft,priv_t *p,FILE *fp,char mode)
{
  memset(ft,0,sizeof(*ft));memset(p,0,sizeof(*p));
  ft->fp=fp;ft->priv=p;ft->mode=mode;ft->filename=(char*)"vorbis-physical";
  ft->signal.rate=48000;ft->signal.channels=1;ft->signal.length=N;
  ft->encoding.compression=HUGE_VAL;ft->seekable=0;
}
static int replace(FILE *fp,const char *path,int mode)
{
  int fd=open(path,mode);
  if(fd<0)return -1;
  int rc=dup2(fd,fileno(fp));close(fd);return rc<0?-1:0;
}
int main(int argc,char **argv)
{
  unsigned rng=1;int failures=0;
  C(argc==2);FILE *normal=fopen(argv[1],"wb");C(normal);
  for(unsigned i=0;i<N;i++){rng=rng*1664525u+1013904223u;input[i]=(int32_t)(rng&0xffff0000u);}
  for(int k=0;k<8;k++){
    FILE *fp=tmpfile();sox_format_t ft;priv_t p;int rc,err;
    C(fp && !setvbuf(fp,NULL,_IONBF,0));init(&ft,&p,fp,'w');
    if(k==3){
      C(!replace(fp,"/dev/full",O_WRONLY));
      rc=startwrite_vorbis(&ft);err=ft.sox_errno;
      printf("header rc=%d error=%d released=%d\n",rc,err,p.vorbis_enc_data==NULL);
      if(rc!=SOX_EOF || err!=ENOSPC || p.vorbis_enc_data)++failures;
    }else if(k==4){
      init(&ft,&p,fp,'r');
      rc=startread_vorbis(&ft);
      printf("invalid input rc=%d error=%d released=%d\n",rc,ft.sox_errno,p.vf==NULL);
      if(rc!=SOX_EOF || !ft.sox_errno || p.vf)++failures;
    }else{
      C(startwrite_vorbis(&ft)==SOX_SUCCESS);
      printf("case=%d open-error=%d\n",k,ft.sox_errno);
      if(ft.sox_errno)++failures;
      if(k==7){
        C(!replace(fp,"/dev/full",O_WRONLY));
        C(write_samples_vorbis(&ft,input,N)==0 && ft.sox_errno==ENOSPC);
        C(!replace(fp,"/dev/null",O_RDONLY));
      }else C(write_samples_vorbis(&ft,input,k==1?512:N)==(size_t)(k==1?512:N));
      if(k==1) C(!replace(fp,"/dev/full",O_WRONLY));
      rc=stopwrite_vorbis(&ft);err=ft.sox_errno;
      printf("case=%d writer-close=%d error=%d\n",k,rc,err);
      if(k==1||k==7){if(rc!=SOX_EOF || err!=ENOSPC)++failures;}
      else {
        if(rc!=SOX_SUCCESS || err)++failures;
        C(!fseeko(fp,0,SEEK_SET));init(&ft,&p,fp,'r');
        if(k>=5)ft.seekable=1;
        C(startread_vorbis(&ft)==SOX_SUCCESS);
        sox_sample_t buf[1024];size_t n,total=0;
        C(read_samples_vorbis(&ft,buf,1024)==1024);total=1024;
        if(k==0)C(fwrite(buf,sizeof(*buf),1024,normal)==1024);
        if(k==2) C(!replace(fp,"/dev/null",O_WRONLY));
        if(k>=5){
          if(k==5){
            int pipefd[2];C(!pipe(pipefd) && !close(pipefd[1]) && dup2(pipefd[0],fileno(fp))>=0 && !close(pipefd[0]));
            int seek_rc=seek_vorbis(&ft,N-4096);
            printf("physical seek rc=%d error=%d\n",seek_rc,ft.sox_errno);
            C(seek_rc==SOX_EOF && ft.sox_errno==ESPIPE);
          }else{
            C(seek_vorbis(&ft,N-4096)==SOX_SUCCESS);total=N-4096;
          }
        }
        while(k!=5 && (n=read_samples_vorbis(&ft,buf,1024))){if(k==0)C(fwrite(buf,sizeof(*buf),n,normal)==n);total+=n;C(total<=N);}
        rc=stopread_vorbis(&ft);
        printf("case=%d samples=%zu reader-close=%d error=%d\n",k,total,rc,ft.sox_errno);
        if(k==5){if(rc!=SOX_EOF || ft.sox_errno!=ESPIPE)++failures;}
        else if(k==2){if(total>=N || rc!=SOX_EOF || ft.sox_errno!=EBADF)++failures;}
        else if(total!=N || rc!=SOX_SUCCESS || ft.sox_errno)++failures;
        sox_delete_comments(&ft.oob.comments);
      }
    }
    C(!fclose(fp));
  }
  C(!fclose(normal));
  return failures?1:0;
}
