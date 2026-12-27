/* Simulated host availability, real format open and destination. */
#include "sox_i.h"
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while (0)
int main(int argc,char **argv)
{
  sox_signalinfo_t sig={48000,1,16,16,NULL};
  sox_format_t *ft;
  FILE *f;
  char marker[5]={0};
  CHECK(argc==3);
  CHECK(!setenv("P66_RAW_MEM_KB",argv[1],1));
  CHECK(sox_init()==SOX_SUCCESS);
  lsx_dsd_memory_begin();
  if (!strcmp(argv[2],"headroom")) {
    CHECK(lsx_dsd_memory_claim(65536));
    CHECK(!lsx_dsd_memory_claim(1));
    lsx_dsd_memory_release(65536);
    CHECK(!lsx_dsd_memory_used());
    return 0;
  }
  sox_globals.bufsiz=1024*1024;
  f=fopen(argv[2],"wb"); CHECK(f);
  CHECK(fwrite("keep",1,4,f)==4);CHECK(!fclose(f));
  ft=sox_open_write(argv[2],&sig,NULL,"wav",NULL,NULL);
  if (ft) sox_close(ft);
  f=fopen(argv[2],"rb");CHECK(f);
  CHECK(fread(marker,1,4,f)==4);CHECK(!fclose(f));
  CHECK(!ft && !strcmp(marker,"keep"));
  remove(argv[2]);
  return 0;
}
