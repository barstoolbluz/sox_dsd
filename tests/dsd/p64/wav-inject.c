/* Real files, simulated free space and exact output reservation errors. */
#define _GNU_SOURCE
#include <sys/statvfs.h>
#include <sys/types.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
int __real_fstatvfs(int,struct statvfs *);
int __real_statvfs(const char *,struct statvfs *);
int __real_posix_fallocate(int,off_t,off_t);
static int mode(const char *s)
{
  const char *m=getenv("P64_WAV_ERROR");
  return m && !strcmp(m,s);
}
int __wrap_fstatvfs(int fd,struct statvfs *st)
{
  int rc=__real_fstatvfs(fd,st);
  if (!rc && mode("space")) st->f_bavail=0;
  return rc;
}
int __wrap_statvfs(const char *path,struct statvfs *st)
{
  int rc=__real_statvfs(path,st);
  if (!rc && mode("space")) st->f_bavail=0;
  return rc;
}
int __wrap_posix_fallocate(int fd,off_t at,off_t len)
{
  if ((mode("header") && at==0) || (mode("payload") && at>0) || (mode("pad") && at>0 && len==1)) return ENOSPC;
  return __real_posix_fallocate(fd,at,len);
}
