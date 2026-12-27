/* Physical anonymous tmpfs spools. Simulate the available-memory snapshot. */
#include "sox_i.h"
#include "dsd_f64.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
extern void lsx_dsd_memory_begin(void) __attribute__((weak));
extern uint64_t lsx_dsd_memory_used(void) __attribute__((weak));
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
int main(int argc,char **argv)
{
  lsx_dsd_f64_spool a={0},b={0};
  double words[1024]={0};
  struct stat st;
  int fd,ok;
  CHECK(argc==2 && sysconf(_SC_PAGESIZE)==4096);
  sox_globals.tmp_path=argv[1];
  CHECK(!setenv("P63_MEM_KB","12",1));
  if (lsx_dsd_memory_begin) lsx_dsd_memory_begin();
  CHECK(lsx_dsd_f64_spool_open(&a,48000,1)==PCM_F64_OK);
  CHECK(lsx_dsd_f64_spool_open(&b,48000,1)==PCM_F64_OK);
  CHECK(lsx_dsd_f64_spool_append(&a,words,256)==PCM_F64_OK);
  CHECK(lsx_dsd_f64_spool_append(&a,words,256)==PCM_F64_OK);
  CHECK(lsx_dsd_f64_spool_append(&b,words,512)==PCM_F64_OK);
  fd=fileno(a.file);
  ok=lsx_dsd_f64_spool_append(&a,words,1024)==PCM_F64_IO && a.frames==512;
  ok &= lsx_dsd_f64_spool_append(&a,words,1)==PCM_F64_IO;
  ok &= lsx_dsd_f64_spool_rewind(&a)==PCM_F64_IO;
  CHECK(!fflush(a.file) && !fstat(fd,&st));
  ok &= st.st_size==4096;
  ok &= lsx_dsd_f64_spool_close(&a)==PCM_F64_IO;
  ok &= fcntl(fd,F_GETFD)==-1 && errno==EBADF;
  ok &= lsx_dsd_f64_spool_close(&b)==PCM_F64_OK;
  if (lsx_dsd_memory_used) ok &= lsx_dsd_memory_used()==0;
  printf("aggregate live spool memory, no duplicate page charge, permanent fatal state, close: %s\n",ok?"PASS":"FAIL");
  return !ok;
}
