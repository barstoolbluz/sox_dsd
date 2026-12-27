/* Test-only disk budget. The real filesystem allocates admitted extents. */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/statvfs.h>
int __real_posix_fallocate(int, off_t, off_t);
int __wrap_posix_fallocate(int fd, off_t offset, off_t length)
{
  const char *limit=getenv("P59_TEST_DISK_LIMIT");
  const char *max=getenv("P59_TEST_MAX_ALLOCATION");
  if (max && (length<0 || (uint64_t)length>strtoull(max,NULL,10)))
    return ENOSPC;
  if (limit && (offset<0 || length<0 ||
      (uint64_t)offset>strtoull(limit,NULL,10) ||
      (uint64_t)length>strtoull(limit,NULL,10)-(uint64_t)offset))
    return ENOSPC;
  return __real_posix_fallocate(fd,offset,length);
}

int __real_fstatvfs(int, struct statvfs *);
int __wrap_fstatvfs(int fd, struct statvfs *st)
{
  int rc=__real_fstatvfs(fd,st);
  const char *blocks=getenv("P59_TEST_AVAILABLE_BLOCKS");
  if (!rc && blocks) {
    st->f_frsize=4096;
    st->f_bavail=strtoull(blocks,NULL,10);
  }
  return rc;
}
