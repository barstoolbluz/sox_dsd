/* Actual FLAC stream state machines and physical descriptor failures.
 * The wrappers only record cleanup and switch the admitted read descriptor
 * immediately before the real seek helper; no codec status is fabricated. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include "../../../src/flac.c"
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static unsigned enc_deleted, dec_deleted, meta_deleted, seek_hits;
static int inject_seek;
void __real_FLAC__stream_encoder_delete(FLAC__StreamEncoder *);
void __wrap_FLAC__stream_encoder_delete(FLAC__StreamEncoder *p)
{++enc_deleted; __real_FLAC__stream_encoder_delete(p);}
void __real_FLAC__stream_decoder_delete(FLAC__StreamDecoder *);
void __wrap_FLAC__stream_decoder_delete(FLAC__StreamDecoder *p)
{++dec_deleted; __real_FLAC__stream_decoder_delete(p);}
void __real_FLAC__metadata_object_delete(FLAC__StreamMetadata *);
void __wrap_FLAC__metadata_object_delete(FLAC__StreamMetadata *p)
{++meta_deleted; __real_FLAC__metadata_object_delete(p);}
int __real_lsx_seeki(sox_format_t *, off_t, int);
int __wrap_lsx_seeki(sox_format_t *ft, off_t offset, int whence)
{
  if(inject_seek) {
    int p[2];
    if(pipe(p) || close(p[1]) || dup2(p[0],fileno(ft->fp))<0 || close(p[0])) abort();
    inject_seek=0;
    ++seek_hits;
    int r=__real_lsx_seeki(ft,offset,whence);
    printf("physical delayed seek helper=%d errno=%d latched=%d\n",r,errno,ft->sox_errno);
    if(r!=ESPIPE || ft->sox_errno!=ESPIPE) abort();
    return r;
  }
  return __real_lsx_seeki(ft,offset,whence);
}
static void init(sox_format_t *ft,priv_t *p,FILE *fp,char mode)
{
  memset(ft,0,sizeof(*ft)); memset(p,0,sizeof(*p));
  ft->fp=fp; ft->priv=p; ft->mode=mode; ft->seekable=1;
  ft->filename=(char*)"synthetic-stream";
  ft->signal.rate=48000; ft->signal.channels=1; ft->signal.length=16384;
  ft->encoding.bits_per_sample=16; ft->encoding.compression=0;
}
int main(void)
{
  sox_format_t ft; priv_t p; sox_sample_t samples[16384]={0}, out[16];
  FILE *fp; int fd, st, fail=0;
  /* Whole-stream success and actual seek control. */
  fp=tmpfile(); C(fp && !setvbuf(fp,NULL,_IONBF,0));
  init(&ft,&p,fp,'w'); C(start_write(&ft)==SOX_SUCCESS);
  for(unsigned j=0;j<16384;++j) samples[j]=(sox_sample_t)((j%97)*65536);
  C(write_samples(&ft,samples,16384)==16384);
  C(stop_write(&ft)==SOX_SUCCESS && !ft.sox_errno && enc_deleted==1 && meta_deleted==1);
  C(!fflush(fp) && !fseeko(fp,0,SEEK_SET));
  init(&ft,&p,fp,'r'); C(start_read(&ft)==SOX_SUCCESS);
  C(read_samples(&ft,out,16)==16 && !memcmp(out,samples,sizeof(out)));
  C(seek(&ft,8000)==SOX_SUCCESS);
  C(read_samples(&ft,out,16)==16 && !memcmp(out,samples+8000,sizeof(out)) && !ft.sox_errno);
  puts("control: complete write, read, seek and exact samples pass");
  /* Length is a real regular-file length up to the actual seek call. */
  C(seek(&ft,16000)==SOX_SUCCESS); inject_seek=1;
  size_t n=read_samples(&ft,out,16);
  printf("delayed seek: n=%zu errno=%d hit=%u eof=%d\n",n,ft.sox_errno,seek_hits,p.eof);
  C(seek_hits==1 && n==0 && p.eof && !p.req_buffer);
  if(ft.sox_errno!=ESPIPE) {puts("FAIL delayed seek lost physical errno");fail=1;}
  stop_read(&ft); C(dec_deleted==1 && !p.leftover_buf && !fclose(fp));
  /* Pending short frame is physically rejected only during finish. */
  fp=tmpfile(); C(fp && !setvbuf(fp,NULL,_IONBF,0));
  init(&ft,&p,fp,'w'); C(start_write(&ft)==SOX_SUCCESS);
  C(write_samples(&ft,samples,16)==16 && !ft.sox_errno);
  fd=open("/dev/full",O_WRONLY); C(fd>=0 && dup2(fd,fileno(fp))>=0 && !close(fd));
  st=stop_write(&ft);
  printf("finish refusal: status=%d errno=%d encoder_deletes=%u metadata_deletes=%u\n",st,ft.sox_errno,enc_deleted,meta_deleted);
  C(st==SOX_EOF && enc_deleted==2 && meta_deleted==2);
  if(ft.sox_errno!=ENOSPC) {puts("FAIL finish lost physical errno");fail=1;}
  C(!fclose(fp));
  /* Physical error already latched in write, before finish. */
  fp=tmpfile(); C(fp && !setvbuf(fp,NULL,_IONBF,0));
  init(&ft,&p,fp,'w'); C(start_write(&ft)==SOX_SUCCESS);
  fd=open("/dev/full",O_WRONLY); C(fd>=0 && dup2(fd,fileno(fp))>=0 && !close(fd));
  n=write_samples(&ft,samples,16384);
  printf("prior write refusal: n=%zu errno=%d\n",n,ft.sox_errno);
  C(!n && ft.sox_errno==ENOSPC);
  st=stop_write(&ft);
  printf("prior refusal finish: status=%d errno=%d encoder_deletes=%u metadata_deletes=%u\n",st,ft.sox_errno,enc_deleted,meta_deleted);
  C(st==SOX_EOF && enc_deleted==3 && meta_deleted==3);
  if(ft.sox_errno!=ENOSPC) {puts("FAIL cleanup lost prior physical errno");fail=1;}
  C(!fclose(fp));
  return fail;
}
