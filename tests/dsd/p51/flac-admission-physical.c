/* Real libFLAC admission errors. The generic SoX open error path frees priv
 * without calling stop; therefore failed starters own all codec cleanup. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include "../../../src/flac.c"
#define C(x) do{if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static unsigned enc,dec,meta;
void __real_FLAC__stream_encoder_delete(FLAC__StreamEncoder *);
void __wrap_FLAC__stream_encoder_delete(FLAC__StreamEncoder *p){++enc;__real_FLAC__stream_encoder_delete(p);}
void __real_FLAC__stream_decoder_delete(FLAC__StreamDecoder *);
void __wrap_FLAC__stream_decoder_delete(FLAC__StreamDecoder *p){++dec;__real_FLAC__stream_decoder_delete(p);}
void __real_FLAC__metadata_object_delete(FLAC__StreamMetadata *);
void __wrap_FLAC__metadata_object_delete(FLAC__StreamMetadata *p){++meta;__real_FLAC__metadata_object_delete(p);}
static void init(sox_format_t *ft,priv_t *p,FILE *fp,char mode)
{
 memset(ft,0,sizeof(*ft));memset(p,0,sizeof(*p));
 ft->priv=p;ft->fp=fp;ft->mode=mode;ft->seekable=1;ft->filename=(char*)"synthetic-admission";
 ft->signal.rate=48000;ft->signal.channels=1;ft->signal.length=16;
 ft->encoding.bits_per_sample=16;ft->encoding.compression=0;
}
int main(void)
{
 sox_format_t ft;priv_t p;FILE *fp;int fd,st,fail=0;sox_sample_t x[16]={0},y[16];
 fp=tmpfile();C(fp && !setvbuf(fp,NULL,_IONBF,0));init(&ft,&p,fp,'w');
 C(start_write(&ft)==SOX_SUCCESS && write_samples(&ft,x,16)==16 && stop_write(&ft)==SOX_SUCCESS);
 C(enc==1 && meta==1 && !fseeko(fp,0,SEEK_SET));init(&ft,&p,fp,'r');
 C(start_read(&ft)==SOX_SUCCESS && read_samples(&ft,y,16)==16 && !memcmp(x,y,sizeof(x)));
 C(stop_read(&ft)==SOX_SUCCESS && dec==1 && !fclose(fp));
 /* stdio file is admitted, descriptor switched to write-only before decoder
  * first metadata read. No synthetic status or library errno injection. */
 fp=tmpfile();C(fp && !setvbuf(fp,NULL,_IONBF,0));init(&ft,&p,fp,'r');
 fd=open("/dev/null",O_WRONLY);C(fd>=0 && dup2(fd,fileno(fp))>=0 && !close(fd));
 st=start_read(&ft);printf("metadata physical read: status=%d errno=%d deletes=%u\n",st,ft.sox_errno,dec);
 C(st==SOX_EOF);
 if(ft.sox_errno!=EBADF || dec!=2){puts("FAIL metadata read precedence or decoder cleanup");fail=1;if(dec==1)FLAC__stream_decoder_delete(p.decoder);}
 C(!fclose(fp));
 /* Physical EOF without STREAMINFO must not report admission success. */
 fp=tmpfile();C(fp);init(&ft,&p,fp,'r');
 st=start_read(&ft);printf("empty metadata: status=%d errno=%d deletes=%u\n",st,ft.sox_errno,dec);
 if(st!=SOX_EOF || !ft.sox_errno || dec!=3){puts("FAIL empty metadata admission or decoder cleanup");fail=1;if(dec==2)FLAC__stream_decoder_delete(p.decoder);}
 C(!fclose(fp));
 /* Physical failure writing first FLAC header, including allocated seek
  * table; the caller cannot run stop_write on an uninitialized encoder. */
 fp=fopen("/dev/full","wb");C(fp && !setvbuf(fp,NULL,_IONBF,0));init(&ft,&p,fp,'w');ft.seekable=0;
 st=start_write(&ft);printf("header physical write: status=%d errno=%d enc=%u meta=%u\n",st,ft.sox_errno,enc,meta);
 C(st==SOX_EOF);
 if(ft.sox_errno!=ENOSPC || enc!=2 || meta!=2){puts("FAIL header write precedence or encoder cleanup");fail=1;
  if(enc==1)FLAC__stream_encoder_delete(p.encoder);
  if(meta==1)FLAC__metadata_object_delete(p.metadata[0]);
 }
 C(!fclose(fp));return fail;
}
