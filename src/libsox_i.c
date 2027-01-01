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
#include <stdatomic.h>
#include <stddef.h>
#include <inttypes.h>
#include <signal.h>

#if defined(__linux__)
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <sys/statvfs.h>
  #include <sys/vfs.h>
  #include <linux/magic.h>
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

/* The CLI owns one requested-byte budget. This ledger covers explicit
 * allocations and memory-backed file reservations, not allocator internals
 * or kernel charges. Library users retain the previous unlimited policy. */
static atomic_flag dsd_mem_lock=ATOMIC_FLAG_INIT;
static uint64_t dsd_mem_limit=UINT64_MAX,dsd_mem_used,dsd_mem_startup_anon;
static int dsd_mem_active;
static atomic_int dsd_mem_refused;
static uint64_t dsd_spool_hold,dsd_output_hold;
static int dsd_job_admitted;
static void mem_lock(void) {while (atomic_flag_test_and_set(&dsd_mem_lock)) {}}
static void mem_unlock(void) {atomic_flag_clear(&dsd_mem_lock);}

int lsx_dsd_memory_refused(void)
{
  return atomic_load(&dsd_mem_refused);
}

static int mem_refuse(void)
{
  atomic_store(&dsd_mem_refused,1);
  lsx_fail("DSD memory admission: requested byte budget exceeded");
  errno=ENOMEM;
  return 0;
}

int lsx_dsd_memory_refuse(void)
{
  return mem_refuse();
}

#if defined(__linux__)
/* Read only nonnegative, in-range counters. Missing or malformed data
 * contributes no constraint; a known finite maximum still contributes
 * an upper bound when its current usage is unavailable. */
static int dsd_memory_counter(const char *value, uint64_t *out)
{
  char *end;
  uintmax_t n;
  if (*value < '0' || *value > '9') return 0;
  errno=0;
  n=strtoumax(value,&end,10);
  if (errno || *end || n>UINT64_MAX) return 0;
  *out=(uint64_t)n;
  return 1;
}

static int dsd_memory_read_counter(const char *file,uint64_t *out)
{
  char value[64], extra;
  FILE *fp=fopen(file,"r");
  int ok;
  if (!fp) return 0;
  ok=fscanf(fp,"%63s %c",value,&extra)==1 &&
      dsd_memory_counter(value,out);
  fclose(fp);
  return ok;
}

static uint64_t dsd_cgroup_inactive_file(const char *file)
{
  FILE *fp=fopen(file,"r");
  char line[256], key[64], value[64], extra;
  uint64_t n=0;
  if (!fp) return 0;
  while (fgets(line,sizeof(line),fp)) {
    if (sscanf(line,"%63s %63s %c",key,value,&extra)==2 &&
        !strcmp(key,"inactive_file")) {
      (void)dsd_memory_counter(value,&n);
      break;
    }
  }
  fclose(fp);
  return n;
}

/* Only anonymous RSS belongs to the process envelope. File-backed
 * pages may already have been charged to the unit by another process;
 * they must not be credited back (nor may shared-memory RSS). */
static uint64_t dsd_startup_anon(void)
{
  FILE *fp=fopen("/proc/self/status","r");
  char line[256],key[64],value[64],unit[16],extra;
  uint64_t kb=0;
  if (!fp) return 0;
  while (fgets(line,sizeof(line),fp))
    if (sscanf(line,"%63s %63s %15s %c",key,value,unit,&extra)==3 &&
        !strcmp(key,"RssAnon:") && !strcmp(unit,"kB")) {
      if (!dsd_memory_counter(value,&kb) || kb>UINT64_MAX/1024) kb=0;
      break;
    }
  fclose(fp);
  return kb*1024;
}

/* Convert each cgroup ceiling into a total process budget, not a
 * future-growth budget. The startup anonymous RSS is included in the
 * resident floor and runtime ledger allowance, so do not subtract it
 * again from memory.current. Keep other tasks, kernel charges and active
 * file cache in the external share; reclaimable inactive file is excluded.
 * If the proc counter is unavailable the credit is zero. */
static void dsd_cgroup_limit(uint64_t *limit,uint64_t startup_anon)
{
  char line[4096],path[4096],file[8192];
  FILE *fp=fopen("/proc/self/cgroup","r");
  if (!fp) return;
  path[0]=0;
  while (fgets(line,sizeof(line),fp)) {
    if (!strncmp(line,"0::/",4)) {
      size_t n=strcspn(line+3,"\n");
      if (n<sizeof(path)) {memcpy(path,line+3,n);path[n]=0;}
      break;
    }
  }
  fclose(fp);
  if (!path[0] || strstr(path,"/../") || strstr(path,"/./")) return;
  for (;;) {
    uint64_t max_bytes,used;
    snprintf(file,sizeof(file),"/sys/fs/cgroup%s/memory.max",path);
    if (dsd_memory_read_counter(file,&max_bytes)) {
      snprintf(file,sizeof(file),"/sys/fs/cgroup%s/memory.current",path);
      if (dsd_memory_read_counter(file,&used)) {
        uint64_t reclaim;
        snprintf(file,sizeof(file),"/sys/fs/cgroup%s/memory.stat",path);
        reclaim=dsd_cgroup_inactive_file(file);
        used-=reclaim<used?reclaim:used;
        used-=startup_anon<used?startup_anon:used;
        max_bytes=used>=max_bytes?0:max_bytes-used;
      }
      if (max_bytes<*limit) *limit=max_bytes;
    }
    if (!strcmp(path,"/") || !path[0]) break;
    *strrchr(path,'/')=0;
    if (!path[0]) strcpy(path,"/");
  }
}
#endif

void lsx_dsd_memory_begin(void)
{
  uint64_t limit=UINT64_C(32)*1024*1024*1024,startup_anon=0;
#if defined(__linux__)
  char line[256], key[64], value[64], unit[16], extra;
  uint64_t kb, free_kb=0;
  FILE *fp=fopen("/proc/meminfo","r");
  int found=0, have_free=0;
  if (fp) {
    while (fgets(line,sizeof(line),fp)) {
      if (sscanf(line,"%63s %63s %15s %c",key,value,unit,&extra)!=3 ||
          strcmp(unit,"kB") || !dsd_memory_counter(value,&kb))
        continue;
      if (!strcmp(key,"MemAvailable:")) {
        if (kb<limit/1024) limit=kb*1024;
        found=1;break;
      }
      if (!strcmp(key,"MemFree:")) {free_kb=kb;have_free=1;}
    }
    fclose(fp);
  }
  if (!found && have_free && free_kb<limit/1024) limit=free_kb*1024;
  startup_anon=dsd_startup_anon();
  dsd_cgroup_limit(&limit,startup_anon);
#endif
  /* Local admission reserve, not a measured resident-memory upper bound.
   * On tiny budgets the measured whole-resident floors already contain
   * several MiB of margin (owner P86); another 1/8 of the first 16 MiB
   * prevented a FLAC graph from completing initialization at 16 MiB.
   * Reserve 1/32 of that first band and 1/8 of additional capacity.
   * The gradual transition preserves monotonic admission headroom;
   * the existing 2 GiB cap remains. */
  {
    const uint64_t first=UINT64_C(16)*1024*1024;
    uint64_t reserve=(limit<first?limit:first)/32+
        (limit>first?(limit-first)/8:0), cap=UINT64_C(2048)*1024*1024;
    limit-=reserve<cap?reserve:cap;
  }
  mem_lock();
  if (!dsd_mem_active) {dsd_mem_limit=limit;dsd_mem_startup_anon=startup_anon;dsd_mem_active=1;}
  mem_unlock();
}

/* End a CLI-only provisional input-detection budget when every acquired
 * input and the selected output are ordinary PCM. Keep outstanding requested
 * byte charges so checked allocations can still release their ownership. */
void lsx_dsd_memory_end_detection(void)
{
  mem_lock();
  assert(!dsd_job_admitted && !dsd_spool_hold && !dsd_output_hold);
  dsd_mem_active=0;dsd_mem_limit=UINT64_MAX;dsd_mem_startup_anon=0;
  mem_unlock();
}

static uint64_t dsd_mem_peak;  /* lsx_dsd_memory_growth */

int lsx_dsd_memory_check(uint64_t bytes)
{
  int ok;
  mem_lock();
  ok=dsd_mem_used<=dsd_mem_limit && bytes<=dsd_mem_limit-dsd_mem_used;
  mem_unlock();
  return ok?1:mem_refuse();
}

int lsx_dsd_memory_claim(uint64_t bytes)
{
  int ok;
  mem_lock();
  ok=dsd_mem_used<=dsd_mem_limit && bytes<=dsd_mem_limit-dsd_mem_used;
  if (ok) dsd_mem_used+=bytes;
  if (dsd_mem_used>dsd_mem_peak) dsd_mem_peak=dsd_mem_used;
  mem_unlock();
  return ok?1:mem_refuse();
}

/* Would an optional claim leave the mandatory path room to grow? Optional
 * storage (worker teams) must never cause a refusal that serial operation
 * would not see, so this check neither refuses nor latches. Keep half of
 * the remaining budget for the job itself, and at least a bound of what it
 * can still claim: the instance of the output's codec and the growth of the
 * streams' queues, which depend on the channel count and not on the length
 * (test_mandatory_growth.py), and files in memory that no job admission
 * holds already. */
static uint64_t dsd_mem_floor=UINT64_C(16)*1024*1024,dsd_mem_mark;

#if defined(__linux__)
static int dsd_path_in_memory(const char *path)
{
  struct statfs fs;
  char *parent,*slash;
  int rc;
  if (statfs(path,&fs)) {
    if (!(parent=strdup(path))) return 1;
    slash=strrchr(parent,'/');
    if (slash) slash[slash==parent]='\0';
    rc=statfs(slash?parent:".",&fs);
    free(parent);
    if (rc) return 1;
  }
  return (unsigned long)fs.f_type==TMPFS_MAGIC || (unsigned long)fs.f_type==RAMFS_MAGIC;
}
#endif

void lsx_dsd_memory_optional(unsigned channels,FILE *spool,uint64_t spool_bytes,
    const char *output,uint64_t output_bytes)
{
  uint64_t bytes=(4+UINT64_C(6)*channels)*1024*1024;
  if (!lsx_dsd_memory_active()) return;
  if (bytes<UINT64_C(16)*1024*1024) bytes=UINT64_C(16)*1024*1024;
#if defined(__linux__)
  if (!dsd_job_admitted) {
    struct statfs fs;
    if (spool && (fstatfs(fileno(spool),&fs) || (unsigned long)fs.f_type==TMPFS_MAGIC ||
          (unsigned long)fs.f_type==RAMFS_MAGIC))
      bytes=spool_bytes>UINT64_MAX-bytes?UINT64_MAX:bytes+spool_bytes;
    if (output && strcmp(output,"-") && dsd_path_in_memory(output))
      bytes=output_bytes>UINT64_MAX-bytes?UINT64_MAX:bytes+output_bytes;
  }
#else
  (void)spool;(void)spool_bytes;(void)output;(void)output_bytes;
#endif
  mem_lock();
  dsd_mem_floor=bytes;
  mem_unlock();
}
void lsx_dsd_memory_mark(void)
{
  mem_lock();
  dsd_mem_mark=dsd_mem_peak=dsd_mem_used;
  mem_unlock();
}
void lsx_dsd_memory_growth(uint64_t *grown,uint64_t *kept)
{
  mem_lock();
  *grown=dsd_mem_mark?dsd_mem_peak-dsd_mem_mark:0;*kept=dsd_mem_floor;
  mem_unlock();
}

int lsx_dsd_memory_fits(uint64_t bytes)
{
  uint64_t left,floor;
  mem_lock();
  left=!dsd_mem_active?UINT64_MAX:dsd_mem_used<dsd_mem_limit?dsd_mem_limit-dsd_mem_used:0;
  floor=dsd_mem_active?dsd_mem_floor:0;
  mem_unlock();
  return left>floor && bytes<=left-floor && bytes<=left/2;
}

void lsx_dsd_memory_release(uint64_t bytes)
{
  mem_lock();
  if (bytes>dsd_mem_used-dsd_spool_hold-dsd_output_hold) {
    assert(bytes<=dsd_mem_used-dsd_spool_hold-dsd_output_hold);
    dsd_mem_limit=0; /* fail closed if ownership accounting is damaged */
  } else dsd_mem_used-=bytes;
  mem_unlock();
}

uint64_t lsx_dsd_memory_used(void)
{
  uint64_t result;
  mem_lock();result=dsd_mem_used;mem_unlock();
  return result;
}

int lsx_dsd_memory_active(void)
{
  int active;
  mem_lock();active=dsd_mem_active;mem_unlock();
  return active;
}

/* Held bytes already appear in used. A live file claim consumes only
 * its own role's hold and must charge any extra before growing the file. */
static int dsd_file_claim(uint64_t bytes,int output)
{
  uint64_t *hold=output?&dsd_output_hold:&dsd_spool_hold,covered,extra;
  int ok;
  mem_lock();
  covered=bytes<*hold?bytes:*hold;
  extra=bytes-covered;
  ok=dsd_mem_used<=dsd_mem_limit && extra<=dsd_mem_limit-dsd_mem_used;
  if (ok) {*hold-=covered;dsd_mem_used+=extra;}
  mem_unlock();
  return ok?1:mem_refuse();
}

static int dsd_job_hold(uint64_t spool,uint64_t output)
{
  int ok=0,duplicate=0;
  mem_lock();
  if (dsd_job_admitted || dsd_spool_hold || dsd_output_hold) duplicate=1;
  else if (spool<=UINT64_MAX-output && dsd_mem_used<=dsd_mem_limit &&
      spool+output<=dsd_mem_limit-dsd_mem_used) {
    dsd_spool_hold=spool;dsd_output_hold=output;
    dsd_mem_used+=spool+output;dsd_job_admitted=1;ok=1;
  }
  mem_unlock();
  if (duplicate) {errno=EBUSY;return 0;}
  return ok?1:mem_refuse();
}

/* Release only bytes never transferred to a live file. The output remains
 * charged, and anonymous spool closes release their actual allocations. */
void lsx_dsd_job_memory_end(void)
{
  mem_lock();
  dsd_mem_used-=dsd_spool_hold+dsd_output_hold;
  dsd_spool_hold=dsd_output_hold=0;dsd_job_admitted=0;
  mem_unlock();
}

static int dsd_output_hold_extent(uint64_t bytes)
{
  uint64_t extra;
  int ok;
  mem_lock();
  extra=bytes>dsd_output_hold?bytes-dsd_output_hold:0;
  ok=dsd_mem_used<=dsd_mem_limit && extra<=dsd_mem_limit-dsd_mem_used;
  if (ok) {dsd_output_hold+=extra;dsd_mem_used+=extra;}
  mem_unlock();
  return ok?1:mem_refuse();
}

/* A whole-resident minimum is an independent admission check, not an
 * allocation. Only the untracked component is charged: tracked graph
 * buffers and codec allocations remain in their existing ledger entries. */
int lsx_dsd_resident_admit(uint64_t minimum,uint64_t untracked)
{
  static uint64_t held;
  uint64_t used=lsx_dsd_memory_used(),extra;
  const uint64_t startup_allowance=UINT64_C(3)*1024*1024;
  if(!lsx_dsd_memory_active())return 1;
  /* The 4 MiB caller allowance includes 3 MiB of startup/runtime and
   * 1 MiB dirty cache. If startup anonymous RSS exceeds that allowance,
   * carry the excess in the ledger rather than admitting uncharged bytes. */
  if (dsd_mem_startup_anon>startup_allowance) {
    uint64_t excess=dsd_mem_startup_anon-startup_allowance;
    if (untracked>UINT64_MAX-excess) return mem_refuse();
    untracked+=excess;
  }
  extra=untracked>held?untracked-held:0;
  if (!lsx_dsd_memory_check(minimum>used?minimum-used:0) ||
      !lsx_dsd_memory_claim(extra)) {
    lsx_fail("DSD resident admission: graph, worker stacks and output cache cannot fit");
    return 0;
  }
  if(untracked>held)held=untracked;
  return 1;
}

static void stage_writeback(uint64_t pos);

/* Keep dirty regular-file cache bounded on tight budgets. The admitted
 * resident allowance includes 1 MiB of dirty cache.
 * Do not change ordinary jobs, and do not discard tmpfs pages (they were
 * charged separately at the allocation point). */
int lsx_dsd_cache_checkpoint(sox_format_t *ft,size_t bytes)
{
#if defined(__linux__)
  const uint64_t interval=UINT64_C(1)*1024*1024;
  struct stat st;
  struct statfs fs;
  uint64_t pos=ft->tell_off;
  int fd,rc;
  if(pos<=UINT64_MAX-bytes)stage_writeback(pos+bytes);
  if(!dsd_mem_active || dsd_mem_limit>=UINT64_C(128)*1024*1024 ||
     !bytes || !ft->seekable || ft->io_type!=lsx_io_file ||
     !ft->fp || !ft->filename || !*ft->filename || pos>UINT64_MAX-bytes ||
     pos/interval==(pos+bytes)/interval)return 0;
  fd=fileno(ft->fp);
  if(fstat(fd,&st) || fstatfs(fd,&fs))return -1;
  if(!S_ISREG(st.st_mode) || (unsigned long)fs.f_type==TMPFS_MAGIC ||
     (unsigned long)fs.f_type==RAMFS_MAGIC)return 0;
  if(fflush(ft->fp))goto failed;
  do rc=fdatasync(fd);while(rc && errno==EINTR);
  if(rc)goto failed;
  /* A kernel may retain clean pages; they are reclaimable. */
  (void)posix_fadvise(fd,0,0,POSIX_FADV_DONTNEED);
#else
  (void)ft;(void)bytes;
#endif
  return 0;
#if defined(__linux__)
failed:
  lsx_fail_errno(ft,errno?errno:EIO,"DSD output cache checkpoint failed");
  return -1;
#endif
}

/* External codec instances are separate from format-object and stdio
 * charges. Streaming PCM audio extent is not resident codec storage. */
int lsx_dsd_codec_handler(const sox_format_handler_t *h)
{
  static const char *const names[]={
    "flac","vorbis","wv","opus","mp3","mp2","mp1","lame","mad","hip","twolame",
    "amr-nb","amr-wb","sndfile","caf","fap","mat4","mat5","mpc2k","paf",
    "pvf","sd2","sds","w64","xi",NULL
  };
  unsigned i;
  if(!h || !h->names || !h->names[0])return 0;
  for(i=0;names[i];++i)if(!strcmp(h->names[0],names[i]))return 1;
  return 0;
}
int lsx_dsd_codec_admit(const sox_format_handler_t *h,
    const sox_signalinfo_t *signal,int reading)
{
  const uint64_t mib=UINT64_C(1024)*1024;
  uint64_t working,ch,buf=sox_globals.bufsiz;
  const char *name;
  if (!lsx_dsd_memory_active() || !lsx_dsd_codec_handler(h))return 1;
  name=h->names[0];
  /* Input channel counts are not known until the library opens the header.
   * Use the codec's maximum normal multichannel extent for its first claim.
   * These are streaming working-set allowances; OI-W10-14 keeps arbitrary
   * metadata, chained streams and library-internal maxima open. */
  ch=signal && signal->channels?signal->channels:8;
  if(!strcmp(name,"flac")) {
    /* Encoder: 4608-sample maximum preset block, up to sixteen 32-bit
     * arrays per channel (signal, residual, window, stereo and search),
     * rounded to 512 KiB/channel, plus 2 MiB for bitwriter and metadata.
     * Decoder: 65535-sample blocks, three 32-bit arrays/channel + 2 MiB. */
    working=2*mib+min(ch,UINT64_C(8))*(reading?UINT64_C(65536)*12:mib/2);
    if(!reading && signal && signal->rate>0 && signal->length!=SOX_UNKNOWN_LEN) {
      /* The writer adds one seek point per ten seconds. Allow 64 bytes
       * per point (on-disk point is 18 bytes plus allocator/search margin). */
      double points=signal->length/(signal->rate*ch*10.)+1;
      if(points>(double)(UINT64_MAX-working)/64)return 0;
      working+=(uint64_t)points*64;
    }
  } else if(!strcmp(name,"vorbis")) {
    /* 8192-sample transform, PCM/MDCT/window and floor/residue work arrays;
     * 1 MiB/channel leaves room for 32 float arrays, plus 4 MiB for the
     * standard encoder books and Ogg framing. */
    working=4*mib+ch*mib;
  } else if(!strcmp(name,"wv")) {
    /* High-quality WavPack holds a block and channel decorrelation history:
     * allow 2 MiB/channel (262144 int32 samples twice), 2 MiB framing. */
    working=2*mib+ch*2*mib;
  } else if(!strcmp(name,"opus")) {
    /* 120 ms at 48 kHz, 32 float arrays/channel plus 2 MiB framing/state. */
    working=2*mib+ch*mib;
  } else if(!strcmp(name,"mp3") || !strcmp(name,"mp2") ||
      !strcmp(name,"mp1") || !strcmp(name,"lame") || !strcmp(name,"mad") ||
      !strcmp(name,"hip") || !strcmp(name,"twolame")) {
    /* MPEG audio frames and psychoacoustic histories: 2 MiB/channel
     * plus 1 MiB framing, more than 400 1152-sample float frames. */
    working=mib+min(ch,UINT64_C(2))*2*mib;
  } else if(!strcmp(name,"amr-nb") || !strcmp(name,"amr-wb")) {
    /* Mono speech codec, 20 ms frame: 1 MiB includes state and margin. */
    working=mib;
  } else {
    /* libsndfile PCM containers: fixed header/parser and conversion
     * workspace (2 MiB), plus 2 MiB for uncommon container/codec state.
     * MAT, CAF and other compressed or arbitrary metadata cases are not
     * established as universally bounded; see OI-W10-14. */
    working=(!strcmp(name,"w64")?2:4)*mib;
  }
  /* One additional handler conversion buffer, with realloc overlap.
   * The format-object and its stdio buffer are already charged. */
  if(buf>(UINT64_MAX-working)/8 ||
      !lsx_dsd_memory_claim(working+buf*8)) {
    lsx_fail("DSD codec instance admission: %s",name);
    return 0;
  }
  return 1;
}

/* Charge the complete new allocation while the old allocation is live.
 * The header preserves malloc alignment and travels with its allocation. */
typedef union {max_align_t align;size_t bytes;} dsd_alloc_header;
size_t lsx_dsd_alloc_charge(size_t bytes)
{
  return bytes>SIZE_MAX-sizeof(dsd_alloc_header)?0:bytes+sizeof(dsd_alloc_header);
}
void *lsx_dsd_malloc(size_t bytes)
{
  dsd_alloc_header *h;
  if (bytes>SIZE_MAX-sizeof(*h)) {mem_refuse();return NULL;}
  bytes+=sizeof(*h);
  if (!lsx_dsd_memory_claim(bytes)) return NULL;
  h=malloc(bytes);
  if (!h) {lsx_dsd_memory_release(bytes);return NULL;}
  h->bytes=bytes;
  return h+1;
}
void *lsx_dsd_calloc(size_t n,size_t size)
{
  void *p;
  if (size && n>SIZE_MAX/size) {mem_refuse();return NULL;}
  p=lsx_dsd_malloc(n*size);
  if (p) memset(p,0,n*size);
  return p;
}
void lsx_dsd_free(void *p)
{
  if (p) {
    dsd_alloc_header *h=(dsd_alloc_header *)p-1;
    size_t bytes=h->bytes;
    free(h);lsx_dsd_memory_release(bytes);
  }
}
void *lsx_dsd_realloc(void *p,size_t bytes)
{
  void *q;
  size_t old;
  if (!p) return lsx_dsd_malloc(bytes);
  old=((dsd_alloc_header *)p-1)->bytes-sizeof(dsd_alloc_header);
  q=lsx_dsd_malloc(bytes);
  if (q) {memcpy(q,p,old<bytes?old:bytes);lsx_dsd_free(p);}
  return q;
}

#if defined(__linux__)
static int dsd_memory_file_size(const struct statfs *fs,uint64_t bytes,uint64_t *out)
{
  uint64_t unit,blocks;
  long page;
  *out=0;
  if (!dsd_mem_active || (unsigned long)fs->f_type!=TMPFS_MAGIC &&
      (unsigned long)fs->f_type!=RAMFS_MAGIC) return 1;
  page=sysconf(_SC_PAGESIZE);
  if (page<=0 || fs->f_bsize<=0) {errno=EIO;return 0;}
  unit=(uint64_t)page;
  if ((uint64_t)fs->f_bsize>unit) unit=(uint64_t)fs->f_bsize;
  blocks=bytes/unit+!!(bytes%unit);
  if (blocks>UINT64_MAX/unit) {errno=EOVERFLOW;return 0;}
  *out=blocks*unit;
  return 1;
}
static int dsd_memory_fd_size(int fd,uint64_t bytes,uint64_t *out)
{
  struct statfs fs;
  if (!dsd_mem_active) {*out=0;return 1;}
  return !fstatfs(fd,&fs) && dsd_memory_file_size(&fs,bytes,out);
}
#endif

/* Reserve the actual codec write range, including header, seeks and flush
 * callbacks. KEEP_SIZE is important: libsndfile and FLAC consult the
 * logical file extent and must not observe unwritten reservation bytes. */
int lsx_dsd_codec_output_reserve(sox_format_t *ft,size_t bytes)
{
#if defined(__linux__)
  struct stat st;
  off_t pos;
  uint64_t end,old,required,prior;
  int rc;
  if (!bytes || !lsx_dsd_memory_active() || !lsx_dsd_codec_handler(&ft->handler) ||
      !ft->seekable || ft->io_type!=lsx_io_file || !ft->filename || !*ft->filename)
    return 0;
  if (fstat(fileno(ft->fp),&st))goto failed;
  if (!S_ISREG(st.st_mode))return 0;
  pos=ftello(ft->fp);
  if (pos<0 || bytes>(uint64_t)INT64_MAX-(uint64_t)pos) {
    errno=EFBIG;goto failed;
  }
  end=(uint64_t)pos+bytes;
  old=max((uint64_t)st.st_size,(uint64_t)pos);
  if(!dsd_memory_fd_size(fileno(ft->fp),end,&required) ||
     !dsd_memory_fd_size(fileno(ft->fp),old,&prior))goto failed;
  if(required>prior && !dsd_file_claim(required-prior,1)) {errno=ENOMEM;goto failed;}
  do rc=fallocate(fileno(ft->fp),FALLOC_FL_KEEP_SIZE,pos,(off_t)bytes);
  while(rc<0 && errno==EINTR);
  if(rc)goto failed;
#else
  (void)ft;(void)bytes;
#endif
  return 0;
#if defined(__linux__)
failed:
  rc=errno?errno:EIO;
  lsx_fail_errno(ft,rc,"DSD codec output reservation: %s",strerror(rc));
  lsx_fail("DSD codec output reservation: %s",strerror(rc));
  return -1;
#endif
}

/* Linux allocation is a kernel/filesystem reservation, not a sampled free
 * space estimate. The filesystem arbitrates simultaneous channel spools.
 * Use the actual logical write position (includes pending stdio bytes),
 * rather than a source-frame count or an untrusted input length.
 * This helper is only for sequential writes to seekable regular files.
 * A failed write after successful reservation remains an ordinary I/O error;
 * callers discard the job and close the spool on either failure. */
static int dsd_disk_reserve(FILE *fp, uint64_t bytes, uint64_t *charged, const char *what,int output)
{
  if (!bytes) return 0;
#if defined(__linux__)
  {
    off_t pos=ftello(fp), end;
    int rc;
    uint64_t required=0,delta=0;
    if (pos<0) rc=errno?errno:EIO;
    else if (bytes>(uint64_t)INT64_MAX-(uint64_t)pos ||
        (end=(off_t)((uint64_t)pos+bytes))<0 ||
        (uint64_t)end!=(uint64_t)pos+bytes) rc=EFBIG;
    else {
      if (!dsd_memory_fd_size(fileno(fp),(uint64_t)end,&required)) rc=errno?errno:EIO;
      else {
        if (required>*charged) delta=required-*charged;
        if (!(output<0?lsx_dsd_memory_claim(delta):dsd_file_claim(delta,output))) rc=ENOMEM;
        else {
          do rc=posix_fallocate(fileno(fp),pos,end-pos); while (rc==EINTR);
          /* A failed filesystem reservation may have allocated part of
           * the range. Retain its charge until the anonymous spool closes
           * or the CLI exits. */
          *charged+=delta;
        }
      }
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
  (void)charged;
  (void)output;
#endif
  return 0;
}

int lsx_dsd_spool_reserve(FILE *fp, uint64_t bytes,uint64_t *charged)
{
  return dsd_disk_reserve(fp,bytes,charged,"DSD headroom spool",0);
}

/* Generic graph spools must not consume the native/AUTO spool hold. */
int lsx_dsd_effect_spool_reserve(FILE *fp,size_t samples,size_t width,uint64_t *charged)
{
  if (!lsx_dsd_memory_active()) return 0;
  if (width && samples>UINT64_MAX/width) {errno=EOVERFLOW;return -1;}
  return dsd_disk_reserve(fp,(uint64_t)samples*width,charged,"DSD graph effect spool",-1);
}

/* Admit all known spool bytes before a graph effect starts consuming input.
 * KEEP_SIZE reserves storage without making unwritten samples visible to
 * reverse/repeat/gain at drain, including an upstream early EOF. Multiple
 * flows and effects hold their reservations concurrently. Unknown lengths
 * retain the per-block path. Ordinary PCM/library policy is unchanged. */
FILE *lsx_dsd_effect_spool_open(sox_effect_t *effp,size_t priv,
    uint64_t *charged,uint64_t *state)
{
  FILE *fp;
  *charged=*state=0;
  if (!lsx_dsd_memory_active()) return lsx_tmpfile();
  /* The fixed per-flow state and stdio data buffer remain live until stop. */
  if (priv>UINT64_MAX-BUFSIZ || !lsx_dsd_memory_claim((uint64_t)priv+BUFSIZ))
    return NULL;
  *state=(uint64_t)priv+BUFSIZ;
  fp=lsx_tmpfile();
  if (!fp) goto failure;
#if defined(__linux__)
  if (effp->in_signal.length!=SOX_UNKNOWN_LEN &&
      effp->in_signal.length!=SOX_UNSPEC) {
    uint64_t samples=effp->in_signal.length, bytes, extent;
    off_t end;
    int rc;
    if (effp->flows>1) {
      unsigned ch=effp->in_signal.channels;
      if (!ch) {errno=EINVAL;goto failure;}
      samples=samples/ch+!!(samples%ch);
    }
    if (samples>INT64_MAX/sizeof(sox_sample_t)) {errno=EFBIG;goto failure;}
    bytes=samples*sizeof(sox_sample_t);
    end=(off_t)bytes;
    if (end<0 || (uint64_t)end!=bytes) {errno=EFBIG;goto failure;}
    if (!dsd_memory_fd_size(fileno(fp),bytes,&extent)) goto failure;
    if (!lsx_dsd_memory_claim(extent)) goto failure;
    *charged=extent;
    if (end) {
      do rc=fallocate(fileno(fp),FALLOC_FL_KEEP_SIZE,0,end);
      while (rc && errno==EINTR);
      if (rc) goto failure;
    }
  }
#endif
  return fp;
failure:
  {
    int saved=errno;
    if (fp) lsx_dsd_spool_close(fp,charged);
    lsx_dsd_memory_release(*state);*state=0;
    errno=saved;
    return NULL;
  }
}

/* Release only storage known to disappear on a successful close. */
int lsx_dsd_spool_close(FILE *fp,uint64_t *charged)
{
  int anonymous=0,rc;
#if defined(__linux__)
  struct stat st;
  anonymous=!fstat(fileno(fp),&st) && st.st_nlink==0;
#endif
  rc=lsx_close_tmpfile_checked(fp);
  if (!rc && anonymous) lsx_dsd_memory_release(*charged);
  *charged=0;
  return rc;
}

/* DSD jobs (they have the ledger) and binary64 jobs replace their output
 * only when they succeed, and clean up by file identity. */
static int dsd_stage_allow;
void lsx_dsd_stage_allow(void) {dsd_stage_allow=1;}
int lsx_dsd_stage_allowed(void) {return dsd_stage_allow || lsx_dsd_memory_active();}

/* Resolve the actual target once, while the output descriptor is retained.
 * Never follow a later symlink to decide which file to remove. */
void lsx_dsd_output_target_capture(lsx_dsd_output_target *target,
    const sox_format_t *ft)
{
  lsx_dsd_output_target_release(target,0);
#if defined(__linux__)
  struct stat opened,entry;
  if (!ft || (strcmp(ft->handler.names[0],"dsf") &&
      strcmp(ft->handler.names[0],"dff") && !lsx_dsd_stage_allowed())) return;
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

/* Replacement of an existing regular output of a DSD or binary64 job.
 * The writer gets a new file in the directory of the resolved target, and
 * only a completed job renames it over the target, after the data reached the
 * disk. Every failure and every signal therefore leaves the previous file as
 * it was. The new file has no name until then where the filesystem supports
 * that (O_TMPFILE), so even a killed job leaves nothing behind; elsewhere a
 * fatal signal that can be caught removes it. Where the target's owner, mode or
 * extended attributes cannot be reproduced, its directory is not writable,
 * or the filesystem has less free space than the existing file occupies,
 * the caller overwrites in place, as before 2.0.2. */
#if defined(__linux__)
#include <sys/xattr.h>
#ifndef AT_SYMLINK_FOLLOW
#define AT_SYMLINK_FOLLOW 0x400
#endif
static struct {char *target,*name;int fd,active;dev_t device;ino_t inode;
    uint64_t sent;} dsd_stage={NULL,NULL,-1,0,0,0,0};

/* The named temporary file, for the handler of a signal that ends SoX. */
static char *volatile dsd_stage_doomed;
static const int dsd_stage_signals[]={SIGHUP,SIGINT,SIGQUIT,SIGTERM};

static void stage_signal(int sig)
{
  char *name=dsd_stage_doomed;
  if (name) unlink(name);
  raise(sig); /* SA_RESETHAND: the default action, once this returns */
}

/* Only a default action is replaced: an ignored SIGHUP stays ignored, and the
 * command's own SIGINT and SIGTERM handlers end the job in order. */
static void stage_guard(char *name)
{
  struct sigaction now,want;
  size_t i;
  dsd_stage_doomed=name;
  for (i=0;i<array_length(dsd_stage_signals);++i) {
    if (sigaction(dsd_stage_signals[i],NULL,&now)) continue;
    memset(&want,0,sizeof(want));
    sigemptyset(&want.sa_mask);
    if (name && now.sa_handler==SIG_DFL) {
      want.sa_handler=stage_signal;want.sa_flags=SA_RESETHAND;
    } else if (!name && now.sa_handler==stage_signal) want.sa_handler=SIG_DFL;
    else continue;
    sigaction(dsd_stage_signals[i],&want,NULL);
  }
}

static int stage_attributes(int from,int to,const struct stat *want)
{
  struct stat have;
  char *names=NULL,*value=NULL,*n;
  ssize_t list,size;
  int ok=0;
  if (fstat(to,&have)) return 0;
  if ((have.st_uid!=want->st_uid || have.st_gid!=want->st_gid) &&
      fchown(to,want->st_uid,want->st_gid)) return 0;
  list=flistxattr(from,NULL,0);
  if (list>0) {
    names=malloc((size_t)list);
    if (!names || (list=flistxattr(from,names,(size_t)list))<0) goto done;
    for (n=names;n<names+list;n+=strlen(n)+1) {
      char *fresh;
      size=fgetxattr(from,n,NULL,0);
      if (size<0) goto done;
      fresh=realloc(value,(size_t)size+1);
      if (!fresh) goto done;
      value=fresh;
      size=fgetxattr(from,n,value,(size_t)size);
      /* Security labels follow the directory policy when not settable. */
      if (size<0 || (fsetxattr(to,n,value,(size_t)size,0) &&
          strncmp(n,"security.",9))) goto done;
    }
  } else if (list<0 && errno!=ENOTSUP) goto done;
  ok=!fchmod(to,want->st_mode&07777);
done:
  free(names);free(value);
  return ok;
}

int lsx_dsd_stage_output(const char *path)
{
  struct stat st;
  struct statvfs fs;
  char *target=NULL,*name=NULL,*slash,link[64];
  size_t dir;
  int from=-1,fd=-1,keep=-1;
  if (!lsx_dsd_stage_allowed() || dsd_stage.active || !path || !*path ||
      !(target=realpath(path,NULL))) return -1;
  /* The access that opening the file itself for writing needs. */
  from=open(target,O_RDWR|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  if (from<0 || fstat(from,&st) || !S_ISREG(st.st_mode) || fstatvfs(from,&fs) ||
      (uint64_t)fs.f_bavail*(fs.f_frsize?fs.f_frsize:fs.f_bsize)<
          (uint64_t)st.st_blocks*512+UINT64_C(1048576)) goto done;
  slash=strrchr(target,'/');
  dir=(size_t)(slash-target)+1;
  name=malloc(strlen(target)+16);
  if (!name) goto done;
  memcpy(name,target,dir);name[dir]='\0';
#ifdef O_TMPFILE
  fd=open(name,O_TMPFILE|O_RDWR|O_CLOEXEC,0600);
  if (fd>=0) {
    snprintf(link,sizeof(link),"/proc/self/fd/%d",fd);
    if (access(link,F_OK)) {close(fd);fd=-1;}
    else {free(name);name=NULL;}
  }
#endif
  if (fd<0) {
    sprintf(name+dir,".sox-XXXXXX");
    fd=mkstemp(name);
    if (fd<0) goto done;
  }
  keep=stage_attributes(from,fd,&st)?fcntl(fd,F_DUPFD_CLOEXEC,3):-1;
  if (keep<0) {
    if (name) unlink(name);
    close(fd);fd=-1;
    goto done;
  }
  dsd_stage.target=target;dsd_stage.name=name;dsd_stage.fd=keep;dsd_stage.active=1;
  dsd_stage.device=st.st_dev;dsd_stage.inode=st.st_ino;dsd_stage.sent=0;
  if (name) stage_guard(name);
  target=name=NULL;
  lsx_debug("output is staged beside the existing file");
done:
  if (from>=0) close(from);
  free(target);free(name);
  return fd;
}

int lsx_dsd_stage_active(void) {return dsd_stage.active;}

/* Start the disk writes of the staged file early, without waiting for them, so
 * that the flush before the rename has little left to do. */
static void stage_writeback(uint64_t pos)
{
#ifdef SYNC_FILE_RANGE_WRITE
  const uint64_t interval=UINT64_C(1)*1024*1024;
  if (!dsd_stage.active || pos/interval<=dsd_stage.sent/interval) return;
  (void)sync_file_range(dsd_stage.fd,(off_t)dsd_stage.sent,
      (off_t)(pos-dsd_stage.sent),SYNC_FILE_RANGE_WRITE);
  dsd_stage.sent=pos;
#else
  (void)pos;
#endif
}

/* NULL if a rename may replace the target: it is still the file that was
 * checked, or it is gone. */
static const char *stage_target_issue(void)
{
  struct stat entry;
  if (lstat(dsd_stage.target,&entry)) return errno==ENOENT?NULL:strerror(errno);
  return entry.st_dev==dsd_stage.device && entry.st_ino==dsd_stage.inode?NULL:
      "another program replaced it during the job";
}

/* After the writer closed its stream. */
int lsx_dsd_stage_finish(int success)
{
  int rc=0,saved=0;
  const char *issue=NULL;
  if (!dsd_stage.active) return 0;
  if (success) {
    do rc=fsync(dsd_stage.fd); while (rc && errno==EINTR);
    if (rc) saved=errno;
    else if ((issue=stage_target_issue())) rc=-1;
    if (!rc && !dsd_stage.name) {
      const char *slash=strrchr(dsd_stage.target,'/');
      const size_t dir=(size_t)(slash-dsd_stage.target)+1;
      char from[64];
      unsigned i;
      rc=-1;
      dsd_stage.name=malloc(dir+48);
      snprintf(from,sizeof(from),"/proc/self/fd/%d",dsd_stage.fd);
      for (i=0;dsd_stage.name && rc && i<1000;++i) {
        memcpy(dsd_stage.name,dsd_stage.target,dir);
        sprintf(dsd_stage.name+dir,".sox-%ld-%u",(long)getpid(),i);
        rc=linkat(AT_FDCWD,from,AT_FDCWD,dsd_stage.name,AT_SYMLINK_FOLLOW);
        if (rc && errno!=EEXIST) break;
      }
      if (rc) {saved=errno;free(dsd_stage.name);dsd_stage.name=NULL;}
      else stage_guard(dsd_stage.name);
    }
    if (!rc && rename(dsd_stage.name,dsd_stage.target)) {rc=-1;saved=errno;}
    if (rc) lsx_fail("cannot replace `%s': %s; the existing file is unchanged",
        dsd_stage.target,issue?issue:strerror(saved));
  }
  if ((!success || rc) && dsd_stage.name && unlink(dsd_stage.name) && errno!=ENOENT)
    lsx_warn("cannot remove temporary output `%s': %s",dsd_stage.name,strerror(errno));
  stage_guard(NULL);
  close(dsd_stage.fd);
  free(dsd_stage.target);free(dsd_stage.name);
  dsd_stage.target=dsd_stage.name=NULL;dsd_stage.fd=-1;dsd_stage.active=0;
  return rc;
}
#else
int lsx_dsd_stage_output(const char *path) {(void)path;return -1;}
int lsx_dsd_stage_active(void) {return 0;}
static void stage_writeback(uint64_t pos) {(void)pos;}
int lsx_dsd_stage_finish(int success) {(void)success;return 0;}
#endif

int lsx_dsd_output_reserve(sox_format_t *ft, uint64_t bytes,uint64_t *charged)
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
  if (dsd_disk_reserve((FILE *)ft->fp,bytes,charged,"DSD output",1)) {
    int rc=errno;
    lsx_fail_errno(ft,rc,"DSD output: disk reservation failed: %s",strerror(rc));
    return -1;
  }
#else
  (void)ft;
  (void)bytes;
  (void)charged;
#endif
  return 0;
}

/* Initial known-extent admission, not a reservation. In particular, do
 * not eagerly allocate the complete file on tmpfs: that could consume
 * memory before the first PCM block. The actual per-block allocation still
 * checks the filesystem after this snapshot, including other writers. */
static int dsd_file_check_extent(FILE *fp,uint64_t bytes,int output)
{
#if defined(__linux__)
  struct statvfs st;
  uint64_t block,charge;
  if (!bytes) return 0;
  if (fstatvfs(fileno(fp),&st)) return -1;
  block=st.f_frsize?st.f_frsize:st.f_bsize;
  if (!block || st.f_bavail==(fsblkcnt_t)-1) {
    errno=EIO;
    return -1;
  }
  if (!dsd_memory_fd_size(fileno(fp),bytes,&charge)) return -1;
  if (bytes/block+!!(bytes%block)>(uint64_t)st.f_bavail) {
    errno=ENOSPC;
    return -1;
  }
  if (output? !dsd_output_hold_extent(charge): !lsx_dsd_memory_check(charge)) return -1;
#else
  (void)fp;
  (void)bytes;
  (void)output;
#endif
  return 0;
}

int lsx_dsd_spool_check_extent(FILE *fp,uint64_t bytes)
{return dsd_file_check_extent(fp,bytes,0);}
int lsx_dsd_output_check_extent(FILE *fp,uint64_t bytes)
{return dsd_file_check_extent(fp,bytes,1);}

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
 * snapshot: live disk reservations remain authoritative if space changes.
 * Admission also holds the separately rounded memory-backed extents. */
static int dsd_job_disk_files(FILE *spool,uint64_t spool_bytes,
    unsigned spool_files,const char *output,uint64_t output_bytes,int admit)
{
#if defined(__linux__)
  struct stat a={0},b={0};
  struct statvfs sv,ov;
  uint64_t au=0,ab=0,aa=0,bu,bb,ba,am=0,bm=0;
  struct statfs ofs;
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
  if (dsd_mem_active) {
    if (spool && !dsd_memory_fd_size(fileno(spool),spool_bytes,&am)) goto done;
    if ((!strcmp(output,"-")?fstatfs(fileno(stdout),&ofs):statfs(parent?parent:output,&ofs)) ||
        !dsd_memory_file_size(&ofs,output_bytes,&bm)) goto done;
    if (am && spool_files>(UINT64_MAX-bm)/am) {errno=EOVERFLOW;goto done;}
    if (!admit && !lsx_dsd_memory_check(am*spool_files+bm)) goto done;
  }
  if (created && ov.f_files && ov.f_favail==0) {errno=ENOSPC;goto done;}
  if (spool && a.st_dev==b.st_dev) {
    if (au!=bu) {errno=EIO;goto done;}
    /* Compare against the smaller of the two available-block snapshots.
     * Subtract only after checking the first charge, avoiding overflow. */
    if (aa<ba) ba=aa;
    if (ab>ba || bb>ba-ab) {errno=ENOSPC;goto done;}
  } else if ((spool && ab>aa) || bb>ba) {errno=ENOSPC;goto done;}
  if (admit && dsd_mem_active && !dsd_job_hold(am*spool_files,bm)) goto done;
  rc=0;
done:
  {
    int saved=errno;
    free(parent);
    errno=saved;
  }
  return rc;
#else
  (void)spool;(void)spool_bytes;(void)spool_files;(void)output;(void)output_bytes;(void)admit;
  return 0;
#endif
}

int lsx_dsd_job_disk_check_files(FILE *spool,uint64_t spool_bytes,
    unsigned spool_files,const char *output,uint64_t output_bytes)
{return dsd_job_disk_files(spool,spool_bytes,spool_files,output,output_bytes,0);}
int lsx_dsd_job_disk_admit_files(FILE *spool,uint64_t spool_bytes,
    unsigned spool_files,const char *output,uint64_t output_bytes)
{return dsd_job_disk_files(spool,spool_bytes,spool_files,output,output_bytes,1);}
int lsx_dsd_job_disk_admit(FILE *spool,uint64_t spool_bytes,
    const char *output,uint64_t output_bytes)
{return lsx_dsd_job_disk_admit_files(spool,spool_bytes,spool?1u:0u,output,output_bytes);}

int lsx_dsd_job_disk_check(FILE *spool,uint64_t spool_bytes,
    const char *output,uint64_t output_bytes)
{
  return lsx_dsd_job_disk_check_files(spool,spool_bytes,spool?1u:0u,
      output,output_bytes);
}
