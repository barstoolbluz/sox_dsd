#include "sox_i.h"
static unsigned armed, hits;
size_t __real_lsx_writebuf(sox_format_t *,const void *,size_t);
size_t __wrap_lsx_writebuf(sox_format_t *ft,const void *p,size_t n)
{
  if (armed && n) {++hits; errno=ENOSPC; return 0;}
  return __real_lsx_writebuf(ft,p,n);
}
int main(int argc,char **argv)
{
  sox_signalinfo_t sig={44100,2,16,0,NULL};
  sox_sample_t samples[256];
  sox_format_t *f; int rc;
  if(argc!=3 || sox_init()!=SOX_SUCCESS)return 2;
  for(unsigned i=0;i<256;i++)samples[i]=(int)i*65536-8388608;
  f=sox_open_write(argv[1],&sig,NULL,"flac",NULL,NULL);
  if(!f || sox_write(f,samples,256)!=256)return 3;
  armed=atoi(argv[2])!=0;
  rc=sox_close(f);
  printf("armed=%u final-write-refusals=%u close=%d\n",armed,hits,rc);
  if(sox_quit()!=SOX_SUCCESS)return 4;
  return armed ? !(hits && rc!=SOX_SUCCESS): (hits || rc!=SOX_SUCCESS);
}
