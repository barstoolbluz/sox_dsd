/* Simulate only the host available-memory snapshot. File operations are real. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <errno.h>
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *path,const char *mode)
{
  const char *raw=getenv("P66_RAW_MEM_KB"), *kb=getenv("P63_MEM_KB");
  uint64_t value;
  char *end;
  if ((raw || kb) && !strcmp(path,"/proc/meminfo")) {
    /* Historical fixtures express the spendable budget, not total host
     * availability. New reserve tests set the raw snapshot explicitly. */
    errno=0;
    value=strtoull(raw?raw:kb,&end,10);
    if (errno || *end || (!raw && value>UINT64_MAX-2097152)) return NULL;
    if (!raw) value+=2097152;
    FILE *fp=tmpfile();
    if (!fp) return NULL;
    fprintf(fp,"MemAvailable: %" PRIu64 " kB\n",value);
    rewind(fp);
    return fp;
  }
  return __real_fopen(path,mode);
}
