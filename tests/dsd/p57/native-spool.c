/* Physical spool integrity: no final block may be admitted on surplus or short data. */
#include "dsd_f64.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>

static int run(unsigned channels, int mode, size_t frames)
{
  lsx_dsd_f64_spool s;
  double words[8]={.125,-.25,.375,-.5,.625,-.75,.875,-1.};
  double out[8]={0};
  unsigned char extra=0;
  pcm_f64_progress p;
  int fd, good=1, expected=(mode!=0);
  if (lsx_dsd_f64_spool_open(&s,48000,channels)!=PCM_F64_OK ||
      lsx_dsd_f64_spool_append(&s,words,frames)!=PCM_F64_OK ||
      lsx_dsd_f64_spool_rewind(&s)!=PCM_F64_OK) return 0;
  fd=fileno(s.file);
  if (mode==1 && pwrite(fd,&extra,1,frames*channels*sizeof(double))!=1) return 0;
  if (mode==2 && ftruncate(fd,frames*channels*sizeof(double)-1)!=0) return 0;
  if (mode==3 && pwrite(fd,words,sizeof(double),frames*channels*sizeof(double))!=sizeof(double)) return 0;
  if (frames>1) {
    p=lsx_dsd_f64_spool_read(&s,out,1);
    good &= p.status==PCM_F64_OK && p.produced_frames==1;
    good &= !memcmp(out,words,channels*sizeof(double));
  }
  p=lsx_dsd_f64_spool_read(&s,out,0);
  if (frames) good &= p.status==PCM_F64_OK && !p.produced_frames;
  else good &= p.status==(expected?PCM_F64_IO:PCM_F64_DONE) && !p.produced_frames;
  p=lsx_dsd_f64_spool_read(&s,out,4);
  printf("channels=%u mode=%d frames=%zu status=%d produced=%zu\n",channels,mode,frames,p.status,p.produced_frames);
  good &= p.status==(expected?PCM_F64_IO:PCM_F64_DONE);
  good &= p.produced_frames==(expected?0:frames-(frames>1));
  if (!expected && frames) good &= !memcmp(out,words+(frames>1?channels:0),p.produced_frames*channels*sizeof(double));
  p=lsx_dsd_f64_spool_read(&s,out,4);
  good &= p.status==(expected?PCM_F64_IO:PCM_F64_DONE) && !p.produced_frames;
  good &= lsx_dsd_f64_spool_close(&s)==(expected?PCM_F64_IO:PCM_F64_OK);
  errno=0;
  good &= fcntl(fd,F_GETFD)==-1 && errno==EBADF && !s.file;
  printf("  %s\n",good?"PASS":"FAIL");
  return good;
}
int main(void)
{
  int good=1;
  for (unsigned ch=1;ch<=2;ch++) {
    for (int m=0;m<=3;m++) good &= run(ch,m,3);
    good &= run(ch,0,0);
    good &= run(ch,1,0);
  }
  return !good;
}
