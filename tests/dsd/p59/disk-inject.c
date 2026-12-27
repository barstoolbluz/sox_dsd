/* Test-only disk budget. The real filesystem allocates admitted extents. */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/types.h>
int __real_posix_fallocate(int, off_t, off_t);
int __wrap_posix_fallocate(int fd, off_t offset, off_t length)
{
  const char *limit=getenv("P59_TEST_DISK_LIMIT");
  if (limit && (offset<0 || length<0 ||
      (uint64_t)offset>strtoull(limit,NULL,10) ||
      (uint64_t)length>strtoull(limit,NULL,10)-(uint64_t)offset))
    return ENOSPC;
  return __real_posix_fallocate(fd,offset,length);
}
