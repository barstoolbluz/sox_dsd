/* Test-only available block fixtures. Real path/device identity and writes. */
#include <errno.h>
#include <stdlib.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <stdint.h>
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
  if (!rc) inject(st,"P60_SPOOL_BLOCKS");
  return rc;
}
int __real_statvfs(const char *,struct statvfs *);
int __wrap_statvfs(const char *path,struct statvfs *st)
{
  int rc=__real_statvfs(path,st);
  if (!rc) inject(st,"P60_OUTPUT_BLOCKS");
  return rc;
}
