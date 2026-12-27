#define _GNU_SOURCE
#include <sys/types.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
int __real_posix_fallocate(int,off_t,off_t);
int __wrap_posix_fallocate(int fd,off_t at,off_t len)
{
  const char *mode=getenv("P64_WAV_ERROR");
  static unsigned after_header;
  if (at>0) ++after_header;
  if (mode && ((!strcmp(mode,"header") && at==0) ||
      (!strcmp(mode,"payload") && at>0 && after_header==1) ||
      (!strcmp(mode,"pad") && at>0 && len==1 && after_header==2))) return ENOSPC;
  return __real_posix_fallocate(fd,at,len);
}
