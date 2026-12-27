/* Physical spools, with ENOSPC injected at the allocation boundary only. */
#include "sox_i.h"
#include "pcmdsd.h"
#include "dsd_f64.h"
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdlib.h>
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
static int native(void)
{
  lsx_dsd_f64_spool s;
  double input[4]={.01,-.01,.02,-.02},output[4];
  struct stat st;
  int fd,good=1;
  CHECK(!setenv("P59_TEST_DISK_LIMIT","16",1));
  CHECK(lsx_dsd_f64_spool_open(&s,48000,2)==PCM_F64_OK);
  fd=fileno(s.file);
  CHECK(lsx_dsd_f64_spool_append(&s,input,1)==PCM_F64_OK);
  pcm_f64_status rc=lsx_dsd_f64_spool_append(&s,input,1);
  good &= rc==PCM_F64_IO && s.frames==1;
  CHECK(!fflush(s.file) && !fstat(fd,&st));
  good &= st.st_size==16;
  good &= lsx_dsd_f64_spool_append(&s,input,1)==PCM_F64_IO;
  good &= lsx_dsd_f64_spool_rewind(&s)==PCM_F64_IO;
  good &= lsx_dsd_f64_spool_read(&s,output,2).status==PCM_F64_IO;
  good &= lsx_dsd_f64_spool_close(&s)==PCM_F64_IO;
  good &= fcntl(fd,F_GETFD)==-1 && errno==EBADF;
  printf("native: %s\n",good?"PASS":"FAIL");
  return !good;
}
static int legacy(uint32_t hz,uint64_t length)
{
  sox_effect_t e={0};lsx_pcmdsd_private p={0};
  sox_sample_t input[2]={1,-1},output[512];
  size_t n,m;
  struct stat st;
  int fd,good=1;
  CHECK(!setenv("P59_TEST_DISK_LIMIT","4",1));
  e.priv=&p;e.flows=1;e.in_signal.rate=hz;e.in_signal.channels=1;e.in_signal.length=length;
  p.options.rate_hz=2822400;p.options.reference=LSX_DSD_REF_PCM;
  p.options.encode=LSX_DSD_ENCODE_MASTERING;p.options.clip=LSX_DSD_CLIP_ERROR;
  p.options.headroom=LSX_DSD_HEADROOM_AUTO;
  CHECK(lsx_pcmdsd_start(&e)==SOX_SUCCESS && p.scan_file);
  fd=fileno(p.scan_file);
  n=1;m=512;CHECK(lsx_pcmdsd_flow(&e,input,output,&n,&m)==SOX_SUCCESS && n==1 && !m);
  n=1;m=512;
  good &= lsx_pcmdsd_flow(&e,input,output,&n,&m)==LSX_EFF_FATAL && !n && !m;
  good &= p.scan_frames==1 && p.scan_failed;
  CHECK(!fflush(p.scan_file) && !fstat(fd,&st));
  good &= st.st_size==4;
  n=1;m=512;
  good &= lsx_pcmdsd_flow(&e,input,output,&n,&m)==LSX_EFF_FATAL && !n && !m;
  m=512;good &= lsx_pcmdsd_drain(&e,output,&m)==LSX_EFF_FATAL && !m;
  CHECK(lsx_pcmdsd_stop(&e)==SOX_SUCCESS && !p.encoder && !p.scan_file);
  good &= fcntl(fd,F_GETFD)==-1 && errno==EBADF;
  printf("legacy %u length=%" PRIu64 ": %s\n",hz,length,good?"PASS":"FAIL");
  return !good;
}
static int memory_writer(const char *format)
{
  sox_signalinfo_t signal={2822400,1,1,8,NULL};
  sox_encodinginfo_t encoding;
  sox_sample_t samples[8]={1,-1,1,-1,1,-1,1,-1};
  char *bytes=NULL;
  size_t size=0;
  sox_init_encodinginfo(&encoding);
  encoding.encoding=SOX_ENCODING_DSD;encoding.bits_per_sample=1;
  CHECK(!setenv("P59_TEST_DISK_LIMIT","0",1));
  sox_format_t *outfile=sox_open_memstream_write(&bytes,&size,&signal,&encoding,format,NULL);
  CHECK(outfile);
  int good=sox_write(outfile,samples,8)==8;
  good &= sox_close(outfile)==SOX_SUCCESS && size>8;
  free(bytes);
  printf("memory writer %s: %s\n",format,good?"PASS":"FAIL");
  return !good;
}
int main(void)
{
  int rc=native();
  rc|=legacy(48001,SOX_UNKNOWN_LEN);
  rc|=legacy(48000,SOX_UNKNOWN_LEN);
  rc|=legacy(44100,SOX_UNSPEC);
  rc|=legacy(48001,1000);
  CHECK(sox_init()==SOX_SUCCESS);
  rc|=memory_writer("dsf");
  rc|=memory_writer("dff");
  sox_quit();
  return rc;
}
