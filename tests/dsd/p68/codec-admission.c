/* Physical descriptor faults and first-error preservation on the native
 * format callbacks. Sparse extent is metadata only; no large data write. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <unistd.h>
#if defined(P68_WAVPACK)
#include "../../../src/wavpack.c"
#define READ(ft,p,n) ft_read_b_buf(ft,p,n)
#define SEEK(ft) ft_seek_abs(ft,0)
#elif defined(P68_VORBIS)
#include "../../../src/vorbis.c"
#define READ(ft,p,n) callback_read(p,1,n,ft)
#define SEEK(ft) callback_seek(ft,0,SEEK_SET)
#else
#error select codec
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x); ++fails; } } while(0)
#define REQUIRE(x) do { if (!(x)) { perror(#x); return 2; } } while(0)
int main(void)
{
  sox_format_t ft = {0}; priv_t p = {0};
  FILE *fp=tmpfile(); int saved,bad,fails=0; unsigned char data=0;
  REQUIRE(fp && !setvbuf(fp,NULL,_IONBF,0));
  REQUIRE(fputc(42,fp)==42 && !fseeko(fp,0,SEEK_SET));
  ft.fp=fp; ft.priv=&p; ft.filename=(char *)"physical-admission"; ft.seekable=1; ft.mode='r';
  saved=dup(fileno(fp)); bad=open("/dev/null",O_WRONLY);
  REQUIRE(saved>=0 && bad>=0 && dup2(bad,fileno(fp))>=0 && !close(bad));
  CHECK(READ(&ft,&data,1)==0 && ft.sox_errno==EBADF);
  REQUIRE(dup2(saved,fileno(fp))>=0 && !close(saved));
  CHECK(SEEK(&ft)!=0 && ft.sox_errno==EBADF);
  CHECK(READ(&ft,&data,1)==0 && ft.sox_errno==EBADF && data==0);
  REQUIRE(!fclose(fp));

#if defined(P68_WAVPACK)
  memset(&ft,0,sizeof(ft)); memset(&p,0,sizeof(p));
  fp=tmpfile(); REQUIRE(fp);
  ft.fp=fp;ft.priv=&p;ft.filename=(char *)"physical-header";ft.seekable=0;ft.mode='r';
  bad=open("/dev/null",O_WRONLY);
  REQUIRE(bad>=0 && dup2(bad,fileno(fp))>=0 && !close(bad));
  CHECK(start_read(&ft)==SOX_EOF && ft.sox_errno==EBADF && !p.codec);
  REQUIRE(!fclose(fp));
#if HAVE_LIBWAVPACK5
  memset(&ft,0,sizeof(ft)); fp=tmpfile(); REQUIRE(fp);
  ft.fp=fp;ft.seekable=1;ft.mode='r';
  if(sizeof(off_t)>=8) {
    off_t extent=(off_t)(UINT64_C(1)<<32)+123;
    REQUIRE(!ftruncate(fileno(fp),extent));
    CHECK(ft_filelength(&ft)==extent);
  }
  REQUIRE(!fclose(fp));
#endif
#endif
  printf("physical admission failures=%d\n",fails);
  return fails?1:0;
}
