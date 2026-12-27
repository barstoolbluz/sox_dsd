/* Test-only available block fixtures. Real path/device identity and writes. */
#include <errno.h>
#include <stdlib.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <stdint.h>
#include <sys/stat.h>
#include <string.h>
static void inject(struct statvfs *st,const char *field)
{
  const char *blocks=getenv(field);
  if (blocks) {
    st->f_frsize=4096;
    st->f_bavail=strtoull(blocks,NULL,10);
  }
}
int __real_fstatvfs(int,struct statvfs *);
int __wrap_fstatvfs(int fd,struct statvfs *st)
{
  int rc=__real_fstatvfs(fd,st);
  if (!rc) {
    struct stat info;
    if (!fstat(fd,&info) && info.st_nlink==0)
      inject(st,"P60_SPOOL_BLOCKS");
    else if (getenv("P60_LATE_OUTPUT_BLOCKS"))
      inject(st,"P60_LATE_OUTPUT_BLOCKS");
    else inject(st,"P60_OUTPUT_BLOCKS");
  }
  return rc;
}
int __real_statvfs(const char *,struct statvfs *);
int __wrap_statvfs(const char *path,struct statvfs *st)
{
  int rc=__real_statvfs(path,st);
  if (!rc) inject(st,"P60_OUTPUT_BLOCKS");
  return rc;
}

int __real_posix_fallocate(int,off_t,off_t);
int __wrap_posix_fallocate(int fd,off_t offset,off_t length)
{
  struct stat info;
  if (getenv("P60_FAIL_HEADER") && offset==0 &&
      !fstat(fd,&info) && info.st_nlink>0)
    return ENOSPC;
  return __real_posix_fallocate(fd,offset,length);
}
