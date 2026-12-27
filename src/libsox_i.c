/* libSoX internal functions that apply to both formats and effects
 * All public functions & data are prefixed with lsx_ .
 *
 * Copyright (c) 2008 robs@users.sourceforge.net
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or (at
 * your option) any later version.
 *
 * This library is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this library; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */


#include "sox_i.h"

#if defined(__linux__)
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <sys/statvfs.h>
#endif

#ifdef HAVE_IO_H
  #include <io.h>
#endif

#ifdef HAVE_UNISTD_H
  #include <unistd.h>
#endif

#if defined(_MSC_VER) || defined(__MINGW32__)
  #define MKTEMP_X _O_BINARY|_O_TEMPORARY
#else
  #define MKTEMP_X 0
#endif

#ifndef HAVE_MKSTEMP
  #include <fcntl.h>
  #define mkstemp(t) open(mktemp(t), MKTEMP_X|O_RDWR|O_TRUNC|O_CREAT, S_IREAD|S_IWRITE)
  #define FAKE_MKSTEMP "fake "
#else
  #define FAKE_MKSTEMP
#endif

#ifdef _WIN32
static int check_dir(char * buf, size_t buflen, char const * name)
{
  struct stat st;
  if (!name || lsx_stat(name, &st) || (st.st_mode & S_IFMT) != S_IFDIR)
  {
    return 0;
  }
  else
  {
    strncpy(buf, name, buflen - 1);
    buf[buflen - 1] = 0;
    return strlen(name) == strlen(buf);
  }
}
#endif

/* Windows won't let you delete an open file so we have to remember them
 * and delete them at the end. Every effect that calls lsx_tmpfile() is
 * obbliged to close the file description it returned using lsx_close_tmpfile()
 * otherwise temp files don't get deleted on Windows.
 */
#ifdef _WIN32
/* A simple linked list. No limits here! */
typedef struct cell {
    char *name;        /* Pathname of the temporary file */
    int   fd;          /* What file descriptor was it assigned? */
    struct cell *next; /* Pointer to next cell in the linked list */
} cell_t;

static cell_t *tmpfiles = NULL; /* Head of the linked list of temp files */
#endif

/* Callers of lsx_tmpfile() should call lsx_close_tmpfile() when exiting
 * with the file pointer they were given by lsx_tmpfile(), otherwise
 * temporary files aren't deleted on Windows.
 */
FILE * lsx_tmpfile(void)
{
  char const * path = sox_globals.tmp_path;

  /*
  On Win32, tmpfile() is broken - it creates the file in the root directory of
  the current drive (the user probably doesn't have permission to write there!)
  instead of in a valid temporary directory (like TEMP or TMP). So if tmp_path
  is null, figure out a reasonable default.
  To force use of tmpfile(), set sox_globals.tmp_path = "".
  */
#ifdef _WIN32
  if (!path)
  {
    static char default_path[260] = "";
    if (default_path[0] == 0
        && !check_dir(default_path, sizeof(default_path), getenv("TEMP"))
        && !check_dir(default_path, sizeof(default_path), getenv("TMP"))
    #ifdef __CYGWIN__
        && !check_dir(default_path, sizeof(default_path), "/tmp")
    #endif
        )
    {
      strcpy(default_path, ".");
    }

    path = default_path;
  }
#endif

  if (path && path[0]) {
    /* Emulate tmpfile (delete on close); tmp dir is given tmp_path: */
    char const * const end = "/libSoX.tmp.XXXXXX";
    char * name = lsx_malloc(strlen(path) + strlen(end) + 1);
    int fildes;
    strcpy(name, path);
    strcat(name, end);
    fildes = mkstemp(name);

    if (fildes == -1) {
      free(name);
      return NULL;
    }

#ifdef _WIN32
    {
      /* We tack new ones on the head of the list
       * and then delete them in reverse order. */
      cell_t *new = lsx_malloc(sizeof(cell_t));
      new->name = lsx_strdup(name);
      new->fd = fildes;
      new->next = tmpfiles;
      tmpfiles = new;
    }
#endif

#ifdef HAVE_UNISTD_H
    lsx_debug(FAKE_MKSTEMP "mkstemp, name=%s (unlinked)", name);
# ifndef _WIN32
    lsx_unlink(name);
# endif
#else
    lsx_debug(FAKE_MKSTEMP "mkstemp, name=%s (O_TEMPORARY)", name);
#endif
    free(name);
    return fdopen(fildes, "w+b");
  }

  /* Use standard tmpfile (delete on close); tmp dir is undefined: */
  lsx_debug("tmpfile()");
  return tmpfile();
}

int lsx_close_tmpfile_checked(FILE *fp)
{
#ifdef _WIN32
  cell_t *cp;
  cell_t **prevptr; /* pointer to "next" field of previous cell or to "tmpfiles"
                     * - the pointer to overwrite to delete this cell. */

  /* Find the one to delete. */
  prevptr = &tmpfiles;
  for (cp=tmpfiles; cp != NULL; cp=cp->next) {
    if (fileno(fp) == cp->fd) {
      /* Close before deleting or Windows might refuse */
      int result=fclose(fp);
      unlink(cp->name);
      /* Remove the cell from the list */
      free(cp->name);
      *prevptr = cp->next;
      free(cp);
      return result;
    }
    prevptr = &(cp->next);
  }
#endif
  return fclose(fp);
}

void lsx_close_tmpfile(FILE *fp)
{
  (void)lsx_close_tmpfile_checked(fp);
}

/* Linux allocation is a kernel/filesystem reservation, not a sampled free
 * space estimate. The filesystem arbitrates simultaneous channel spools.
 * Use the actual logical write position (includes pending stdio bytes),
 * rather than a source-frame count or an untrusted input length.
 * This helper is only for sequential writes to seekable regular files.
 * A failed write after successful reservation remains an ordinary I/O error;
 * callers discard the job and close the spool on either failure. */
static int dsd_disk_reserve(FILE *fp, uint64_t bytes, const char *what)
{
  if (!bytes) return 0;
#if defined(__linux__)
  {
    off_t pos=ftello(fp), end;
    int rc;
    if (pos<0) rc=errno?errno:EIO;
    else if (bytes>(uint64_t)INT64_MAX-(uint64_t)pos ||
        (end=(off_t)((uint64_t)pos+bytes))<0 ||
        (uint64_t)end!=(uint64_t)pos+bytes) rc=EFBIG;
    else {
      do rc=posix_fallocate(fileno(fp),pos,end-pos); while (rc==EINTR);
    }
    if (rc) {
      lsx_fail("%s: disk reservation failed: %s",what,strerror(rc));
      errno=rc;
      return -1;
    }
  }
#else
  /* No equivalent reservation has been qualified on this platform. Retain
   * the existing checked-write path; do not claim resource admission. */
  (void)fp;
  (void)what;
#endif
  return 0;
}

int lsx_dsd_spool_reserve(FILE *fp, uint64_t bytes)
{
  return dsd_disk_reserve(fp,bytes,"DSD headroom spool");
}

/* Resolve the actual target once, while the output descriptor is retained.
 * Never follow a later symlink to decide which file to remove. */
void lsx_dsd_output_target_capture(lsx_dsd_output_target *target,
    const sox_format_t *ft)
{
  lsx_dsd_output_target_release(target,0);
#if defined(__linux__)
  struct stat opened,entry;
  if (!ft || (strcmp(ft->handler.names[0],"dsf") &&
      strcmp(ft->handler.names[0],"dff"))) return;
  target->active=1;
  if (!ft->fp || ft->fp==stdout || ft->io_type!=lsx_io_file ||
      !ft->filename || !*ft->filename ||
      fstat(fileno((FILE *)ft->fp),&opened) || !S_ISREG(opened.st_mode))
    return;
  target->path=realpath(ft->filename,NULL);
  if (!target->path) return;
  if (lstat(target->path,&entry) || !S_ISREG(entry.st_mode) ||
      opened.st_dev!=entry.st_dev || opened.st_ino!=entry.st_ino) {
    free(target->path);target->path=NULL;
    return;
  }
  target->device=opened.st_dev;
  target->inode=opened.st_ino;
#else
  (void)ft;
#endif
}

void lsx_dsd_output_target_release(lsx_dsd_output_target *target,int failed)
{
#if defined(__linux__)
  struct stat entry;
  if (failed && target->path && !lstat(target->path,&entry) &&
      S_ISREG(entry.st_mode) && (uintmax_t)entry.st_dev==target->device &&
      (uintmax_t)entry.st_ino==target->inode && unlink(target->path))
    lsx_warn("cannot remove failed DSD output: %s",strerror(errno));
#else
  (void)failed;
#endif
  free(target->path);
  memset(target,0,sizeof(*target));
}

int lsx_dsd_output_reserve(sox_format_t *ft, uint64_t bytes)
{
#if defined(__linux__)
  struct stat st;
  if (!bytes || !ft->seekable || ft->io_type!=lsx_io_file ||
      (ft->filename && !*ft->filename)) return 0; /* memory write API */
  if (fstat(fileno((FILE *)ft->fp),&st)) {
    int rc=errno;
    lsx_fail_errno(ft,rc,"DSD output: cannot inspect disk allocation: %s",strerror(rc));
    return -1;
  }
  /* Device files and other special streams retain their existing I/O
   * contract; only regular files support a checked disk reservation. */
  if (!S_ISREG(st.st_mode)) return 0;
  if (dsd_disk_reserve((FILE *)ft->fp,bytes,"DSD output")) {
    int rc=errno;
    lsx_fail_errno(ft,rc,"DSD output: disk reservation failed: %s",strerror(rc));
    return -1;
  }
#else
  (void)ft;
  (void)bytes;
#endif
  return 0;
}

/* Initial known-extent admission, not a reservation. In particular, do
 * not eagerly allocate the complete file on tmpfs: that could consume
 * memory before the first PCM block. The actual per-block allocation still
 * checks the filesystem after this snapshot, including other writers. */
int lsx_dsd_spool_check_extent(FILE *fp, uint64_t bytes)
{
#if defined(__linux__)
  struct statvfs st;
  uint64_t block;
  if (!bytes) return 0;
  if (fstatvfs(fileno(fp),&st)) return -1;
  block=st.f_frsize?st.f_frsize:st.f_bsize;
  if (!block || st.f_bavail==(fsblkcnt_t)-1) {
    errno=EIO;
    return -1;
  }
  if (bytes/block+!!(bytes%block)>(uint64_t)st.f_bavail) {
    errno=ENOSPC;
    return -1;
  }
#else
  (void)fp;
  (void)bytes;
#endif
  return 0;
}

#if defined(__linux__)
static int disk_blocks(const struct statvfs *st,uint64_t bytes,
    uint64_t *unit,uint64_t *blocks,uint64_t *available)
{
  *unit=st->f_frsize?st->f_frsize:st->f_bsize;
  if (!*unit || st->f_bavail==(fsblkcnt_t)-1 ||
      bytes>(uint64_t)INT64_MAX || (off_t)bytes<0 ||
      (uint64_t)(off_t)bytes!=bytes) {
    errno=EIO;
    return -1;
  }
  *blocks=bytes/ *unit+!!(bytes% *unit);
  *available=(uint64_t)st->f_bavail;
  return 0;
}
#endif

/* Non-destructive initial disk admission. File identities come from the
 * actual spool descriptor and the existing destination or its parent.
 * A newly created output requires its own rounded allocation, even when
 * it shares a filesystem with the spool. Do not count an existing target's
 * occupied blocks as available before the destructive commit. This is a
 * snapshot: live reservations remain authoritative if space changes. */
int lsx_dsd_job_disk_check_files(FILE *spool,uint64_t spool_bytes,
    unsigned spool_files,const char *output,uint64_t output_bytes)
{
#if defined(__linux__)
  struct stat a={0},b={0};
  struct statvfs sv,ov;
  uint64_t au=0,ab=0,aa=0,bu,bb,ba;
  char *parent=NULL,*slash;
  int rc=-1,created=0;
  if (!output || (spool_bytes && !spool) || (!!spool != !!spool_files)) {errno=EINVAL;return -1;}
  if (spool && (fstat(fileno(spool),&a) || fstatvfs(fileno(spool),&sv) ||
      disk_blocks(&sv,spool_bytes,&au,&ab,&aa))) return -1;
  /* Each legacy lane has its own file and its own block rounding. */
  if (spool && ab>UINT64_MAX/spool_files) {errno=EOVERFLOW;return -1;}
  ab*=spool_files;
  if (!strcmp(output,"-")) {
    if (fstat(fileno(stdout),&b)) return -1;
    if (!S_ISREG(b.st_mode)) {errno=EINVAL;return -1;}
    if (fstatvfs(fileno(stdout),&ov)) return -1;
  } else if (!stat(output,&b)) {
    if (!S_ISREG(b.st_mode)) {errno=EINVAL;return -1;}
    if (statvfs(output,&ov)) return -1;
  } else {
    if (errno!=ENOENT) return -1;
    /* A dangling symlink is not a new path. Leave the original intact. */
    if (!lstat(output,&b)) {errno=EINVAL;return -1;}
    if (errno!=ENOENT) return -1;
    parent=strdup(output);
    if (!parent) return -1;
    slash=strrchr(parent,'/');
    if (slash) {
      if (slash==parent) slash[1]='\0';
      else *slash='\0';
    } else {free(parent);parent=strdup(".");if (!parent)return -1;}
    if (stat(parent,&b) || statvfs(parent,&ov)) goto done;
    if (!S_ISDIR(b.st_mode)) {errno=ENOTDIR;goto done;}
    created=1;
  }
  if (disk_blocks(&ov,output_bytes,&bu,&bb,&ba)) goto done;
  if (created && ov.f_files && ov.f_favail==0) {errno=ENOSPC;goto done;}
  if (spool && a.st_dev==b.st_dev) {
    if (au!=bu) {errno=EIO;goto done;}
    /* Compare against the smaller of the two available-block snapshots.
     * Subtract only after checking the first charge, avoiding overflow. */
    if (aa<ba) ba=aa;
    if (ab>ba || bb>ba-ab) {errno=ENOSPC;goto done;}
  } else if ((spool && ab>aa) || bb>ba) {errno=ENOSPC;goto done;}
  rc=0;
done:
  {
    int saved=errno;
    free(parent);
    errno=saved;
  }
  return rc;
#else
  (void)spool;(void)spool_bytes;(void)spool_files;(void)output;(void)output_bytes;
  return 0;
#endif
}

int lsx_dsd_job_disk_check(FILE *spool,uint64_t spool_bytes,
    const char *output,uint64_t output_bytes)
{
  return lsx_dsd_job_disk_check_files(spool,spool_bytes,spool?1u:0u,
      output,output_bytes);
}
