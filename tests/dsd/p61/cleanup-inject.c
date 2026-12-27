/* Real files; simulate ENOSPC before the selected writer reservation. */
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <string.h>

int __real_posix_fallocate(int,off_t,off_t);
int __wrap_posix_fallocate(int fd,off_t offset,off_t length)
{
  const char *stage=getenv("P61_FAIL_STAGE");
  struct stat st;
  if (stage && !fstat(fd,&st) && st.st_nlink &&
      ((!strcmp(stage,"header") && offset==0) ||
       (!strcmp(stage,"body") && offset>0))) {
    const char *path=getenv("P61_RETARGET_PATH");
    const char *target=getenv("P61_RETARGET_TO");
    if (path && target && (unlink(path) || symlink(target,path))) abort();
    return ENOSPC;
  }
  return __real_posix_fallocate(fd,offset,length);
}
