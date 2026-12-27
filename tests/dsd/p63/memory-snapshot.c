/* Simulate only the host available-memory snapshot. File operations are real. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *path,const char *mode)
{
  const char *kb=getenv("P63_MEM_KB");
  if (kb && !strcmp(path,"/proc/meminfo")) {
    FILE *fp=tmpfile();
    if (!fp) return NULL;
    fprintf(fp,"MemAvailable: %s kB\n",kb);
    rewind(fp);
    return fp;
  }
  return __real_fopen(path,mode);
}
