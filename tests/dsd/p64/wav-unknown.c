/* Unknown-length native WAV: physical tmpfs, simulated memory availability. */
#include "sox_i.h"
#include "pcm_f64_io.h"
#include <unistd.h>
#include <sys/stat.h>
extern void lsx_dsd_job_memory_end(void) __attribute__((weak));
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
static double words[8192];
int main(int argc,char **argv)
{
  pcm_f64_format f;
  sox_format_t *ft;
  struct stat st;
  pcm_f64_progress wr;
  off_t header;
  int ok;
  uint64_t retained;
  CHECK(argc==2 && sysconf(_SC_PAGESIZE)==4096);
  CHECK(!setenv("P63_MEM_KB","96",1));
  CHECK(sox_init()==SOX_SUCCESS);
  lsx_dsd_memory_begin();
  CHECK(pcm_f64_format_init(&f,48000,1,false,0)==PCM_F64_OK);
  ft=lsx_pcm_f64_wav_open_write(argv[1],&f,SOX_ENCODING_FLOAT,64,false,"wav",
      NULL,NULL,NULL,NULL,NULL);
  CHECK(ft && !fflush(ft->fp));
  CHECK((header=ftello(ft->fp))>0 && header<4096);
  retained=sizeof(*ft)+strlen(argv[1])+1+sizeof("wav")+ft->handler.priv_size+
      max(sox_globals.bufsiz,(size_t)BUFSIZ)+4096;
  wr=lsx_pcm_f64_wav_write(ft,(pcm_f64_input){words,8192});
  ok=wr.status==PCM_F64_IO && !wr.consumed_frames && ft->olength==0;
  wr=lsx_pcm_f64_wav_write(ft,(pcm_f64_input){words,1});
  ok &= wr.status==PCM_F64_IO && !wr.consumed_frames;
  CHECK(!fflush(ft->fp) && !fstat(fileno(ft->fp),&st));
  ok &= st.st_size==header;
  ok &= sox_close(ft)!=SOX_SUCCESS;
  unlink(argv[1]); /* direct library caller owns the destination */
  if (lsx_dsd_job_memory_end) {
    lsx_dsd_job_memory_end();
    /* Writer scratch is released; retained format/stream and file
     * charges remain. The exact header charge is still one page. */
    ok &= lsx_dsd_memory_used()==retained;
  }
  sox_quit();
  printf("unknown native WAV growth before admission, permanent failure, no committed frames: %s\n",ok?"PASS":"FAIL");
  return !ok;
}
