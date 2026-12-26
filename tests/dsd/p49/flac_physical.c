/* Actual FLAC adapter callbacks, actual libc stream errors. Test-only source
 * inclusion exposes static callbacks without changing their implementation.
 * No replacement for the pinned, configured full codec campaign. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include "../../../src/flac.c"
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
int main(void)
{
  sox_format_t ft;
  int pipefd[2], fd, fail=0;
  FLAC__byte bytes[4];
  size_t n;
  memset(&ft,0,sizeof(ft));
  ft.filename=(char*)"synthetic-physical-control";
  ft.seekable=1;
  ft.fp=tmpfile();
  C(ft.fp && fwrite("abcd",1,4,ft.fp)==4 && fflush(ft.fp)==0);
  int st=decoder_seek_callback(NULL,2,&ft);
  printf("seek-ok status=%d error=%d pos=%ld\n",st,ft.sox_errno,ftell(ft.fp));
  C(st==FLAC__STREAM_DECODER_SEEK_STATUS_OK && !ft.sox_errno && ftell(ft.fp)==2);
  n=2; st=decoder_read_callback(NULL,bytes,&n,&ft);
  C(st==FLAC__STREAM_DECODER_READ_STATUS_CONTINUE && n==2 && !memcmp(bytes,"cd",2));
  n=2; st=decoder_read_callback(NULL,bytes,&n,&ft);
  printf("read-eof status=%d bytes=%zu error=%d feof=%d ferror=%d\n",st,n,ft.sox_errno,!!feof(ft.fp),!!ferror(ft.fp));
  C(st==FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM && !n && !ft.sox_errno && feof(ft.fp) && !ferror(ft.fp));
  C(fclose(ft.fp)==0);
  /* Seekable flag reflects the stream at open; change descriptor to a pipe
   * to model failure after admission. No mocked result, no fabricated errno. */
  memset(&ft,0,sizeof(ft));ft.filename=(char*)"synthetic-pipe";ft.seekable=1;
  C(pipe(pipefd)==0);
  C(close(pipefd[1])==0);
  ft.fp=fdopen(pipefd[0],"rb"); C(ft.fp);
  errno=0;
  st=decoder_seek_callback(NULL,4096,&ft);
  printf("seek-physical status=%d error=%d errno=%d\n",st,ft.sox_errno,errno);
  C(ft.sox_errno==ESPIPE && errno==ESPIPE);
  if(st!=FLAC__STREAM_DECODER_SEEK_STATUS_ERROR) {
    fprintf(stderr,"FAIL physical seek failure reported as success\n");
    fail=1;
  }
  C(fclose(ft.fp)==0);
  /* A readable FILE backed by a write-only descriptor produces EBADF rather
   * than EOF. Use dup2 after valid admission, rather than a fake read count. */
  memset(&ft,0,sizeof(ft));ft.filename=(char*)"synthetic-read-refusal";ft.seekable=1;
  ft.fp=tmpfile();C(ft.fp);
  fd=open("/dev/null",O_WRONLY);C(fd>=0);
  C(dup2(fd,fileno(ft.fp))==fileno(ft.fp));C(close(fd)==0);
  n=sizeof(bytes);errno=0;
  st=decoder_read_callback(NULL,bytes,&n,&ft);
  printf("read-physical status=%d bytes=%zu error=%d feof=%d ferror=%d\n",st,n,ft.sox_errno,!!feof(ft.fp),!!ferror(ft.fp));
  C(st==FLAC__STREAM_DECODER_READ_STATUS_ABORT && !n && ft.sox_errno==EBADF && !feof(ft.fp) && ferror(ft.fp));
  C(fclose(ft.fp)==0);
  /* Actual physical write refusal, with stdio buffering disabled before
   * the first operation: distinguish a codec write error from success. */
  memset(&ft,0,sizeof(ft));ft.filename=(char*)"synthetic-full-device";
  ft.fp=fopen("/dev/full","wb");C(ft.fp);
  C(setvbuf(ft.fp,NULL,_IONBF,0)==0);
  errno=0;
  memset(bytes,0x55,sizeof(bytes));
  st=flac_stream_encoder_write_callback(NULL,bytes,sizeof(bytes),0,0,&ft);
  printf("write-physical status=%d error=%d ferror=%d\n",st,ft.sox_errno,!!ferror(ft.fp));
  /* lsx_writebuf deliberately clears the stdio error after latching errno. */
  C(st==FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR && ft.sox_errno==ENOSPC && !ferror(ft.fp));
  C(fclose(ft.fp)==0);
  return fail;
}
