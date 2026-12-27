/* Unknown legacy/graph PCM WAV: actual tmpfs, simulated available memory. */
#include "sox_i.h"
#include <unistd.h>
#include <sys/stat.h>
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
static sox_sample_t words[8192];
int main(int argc,char **argv)
{
  sox_signalinfo_t sig={48000,1,16,0,NULL};
  sox_encodinginfo_t enc;
  sox_format_t *ft;
  struct stat st;
  off_t header;
  int ok;
  uint64_t held,baseline;
  CHECK(argc==2 && sysconf(_SC_PAGESIZE)==4096);
  CHECK(!setenv("P63_MEM_KB","128",1));
  CHECK(sox_init()==SOX_SUCCESS);
  lsx_dsd_memory_begin();
  sox_init_encodinginfo(&enc);enc.encoding=SOX_ENCODING_SIGN2;enc.bits_per_sample=16;
  ft=sox_open_write(argv[1],&sig,&enc,"wav",NULL,NULL);
  CHECK(ft && !fflush(ft->fp));
  CHECK((header=ftello(ft->fp))>0 && header<4096);
  CHECK(lsx_dsd_memory_used()>=4096 && lsx_dsd_memory_used()<128*1024-4096);
  baseline=sizeof(*ft)+strlen(argv[1])+1+sizeof("wav")+ft->handler.priv_size+
      max(sox_globals.bufsiz,(size_t)BUFSIZ);
  CHECK(lsx_dsd_memory_used()==baseline+4096);
  held=128*1024-lsx_dsd_memory_used()-4096;
  CHECK(lsx_dsd_memory_claim(held));
  CHECK(sox_write(ft,words,512)==512);
  ok=lsx_dsd_memory_used()==baseline+held+4096;
  ok &= sox_write(ft,words,8192)==0 && ft->olength==512;
  ok &= sox_write(ft,words,1)==0 && ft->olength==512;
  CHECK(!fflush(ft->fp) && !fstat(fileno(ft->fp),&st));
  ok &= st.st_size==header+1024;
  ok &= sox_close(ft)!=SOX_SUCCESS;
  lsx_dsd_memory_release(held);
  unlink(argv[1]); /* library caller owns the output pathname */
  lsx_dsd_job_memory_end();
  ok &= lsx_dsd_memory_used()==baseline+4096;
  sox_quit();
  printf("graph WAV unknown: refused growth, permanent error, exact earlier extent: %s\n",ok?"PASS":"FAIL");
  return !ok;
}
