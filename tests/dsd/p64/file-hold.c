/* Known memory-backed extents must protect their budget from heap allocations. */
#include "sox_i.h"
#include <unistd.h>
#include <sys/stat.h>
extern int lsx_dsd_job_disk_admit_files(FILE *,uint64_t,unsigned,const char *,uint64_t) __attribute__((weak));
extern int lsx_dsd_output_check_extent(FILE *,uint64_t) __attribute__((weak));
extern void lsx_dsd_job_memory_end(void) __attribute__((weak));
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
int main(int argc,char **argv)
{
  FILE *a,*b,*out;
  char path[4096];
  uint64_t x=0,y=0,z=0;
  sox_format_t ft={0};
  CHECK(argc==2 && sysconf(_SC_PAGESIZE)==4096);
  CHECK(!setenv("P63_MEM_KB","64",1));
  sox_globals.tmp_path=argv[1];
  lsx_dsd_memory_begin();
  a=lsx_tmpfile();b=lsx_tmpfile();CHECK(a && b);
  CHECK(snprintf(path,sizeof(path),"%s/output",argv[1])<(int)sizeof(path));
  /* A failed disk check creates no hold. */
  CHECK(!setenv("P64_WAV_ERROR","space",1));
  CHECK((lsx_dsd_job_disk_admit_files?lsx_dsd_job_disk_admit_files:
       lsx_dsd_job_disk_check_files)(a,5000,2,path,5000)==-1);
  CHECK(!lsx_dsd_memory_used());
  CHECK(!unsetenv("P64_WAV_ERROR"));
  /* Two lanes each charge two pages, plus two output pages. */
  CHECK((lsx_dsd_job_disk_admit_files?lsx_dsd_job_disk_admit_files:
       lsx_dsd_job_disk_check_files)(a,5000,2,path,5000)==0);
  CHECK(lsx_dsd_memory_used()==24576);
  CHECK(lsx_dsd_memory_claim(40960));
  CHECK(!lsx_dsd_memory_claim(1));
  CHECK(lsx_dsd_job_disk_admit_files(a,5000,2,path,5000)==-1 && errno==EBUSY);
  CHECK(lsx_dsd_spool_reserve(a,20480,&x)==-1 && x==0);
  {struct stat st;CHECK(!fstat(fileno(a),&st) && !st.st_size);}
  out=fopen(path,"w+b");CHECK(out);
  CHECK(!lsx_dsd_output_check_extent(out,5000));
  CHECK(!lsx_dsd_spool_reserve(a,5000,&x));
  CHECK(!lsx_dsd_spool_reserve(b,5000,&y));
  ft.fp=out;ft.seekable=1;ft.io_type=lsx_io_file;ft.filename=path;
  CHECK(!lsx_dsd_output_reserve(&ft,5000,&z));
  CHECK(x==8192 && y==8192 && z==8192 && lsx_dsd_memory_used()==65536);
  CHECK(!lsx_dsd_spool_close(a,&x) && !lsx_dsd_spool_close(b,&y));
  CHECK(!fclose(out) && !unlink(path));
  lsx_dsd_memory_release(40960);
  lsx_dsd_job_memory_end();lsx_dsd_job_memory_end();
  CHECK(lsx_dsd_memory_used()==8192); /* output charge retained */
  a=lsx_tmpfile();CHECK(a);
  CHECK(!lsx_dsd_job_disk_admit_files(a,5000,1,path,5000));
  CHECK(lsx_dsd_memory_used()==24576);
  lsx_dsd_job_memory_end();
  CHECK(lsx_dsd_memory_used()==8192);
  CHECK(!fclose(a));
  out=fopen(path,"w+b");CHECK(out);
  CHECK(!lsx_dsd_output_check_extent(out,5000));
  CHECK(lsx_dsd_job_disk_admit_files(NULL,0,0,path,5000)==-1 && errno==EBUSY);
  lsx_dsd_job_memory_end();
  CHECK(lsx_dsd_memory_used()==8192);
  CHECK(!fclose(out) && !unlink(path));
  puts("known file hold, heap exclusion, descriptor recheck, live transfer, spool cleanup: PASS");
  return 0;
}
