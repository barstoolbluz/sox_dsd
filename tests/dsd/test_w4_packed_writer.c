/* W4: production writer state/acknowledgment comparison. Include both
 * unchanged expanded writer bodies and the packed adapters. Only the I/O
 * boundary is fault-injected, at exact payload byte offsets. */
#include "sox_i.h"
#include "dsd_packed.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>

static uint64_t cutoff=UINT64_MAX;
static int fail_seek,fail_flush,fail_byte,fail_qword;
static unsigned checks,cases;
static size_t audio(sox_format_t *ft,uint8_t *p,size_t n)
{
  uint64_t pos=ft->tell_off;
  if (pos>=cutoff || n>cutoff-pos) {
    size_t keep=pos<cutoff?(size_t)(cutoff-pos):0;
    size_t got=keep?lsx_write_b_buf(ft,p,keep):0;
    ft->sox_errno=EIO;
    return got;
  }
  return lsx_write_b_buf(ft,p,n);
}
static int seek_io(sox_format_t *f,off_t off,int whence)
{return fail_seek?SOX_EOF:lsx_seeki(f,off,whence);}
static int flush_io(sox_format_t *f)
{return fail_flush?SOX_EOF:lsx_flush(f);}
static int byte_io(sox_format_t *f,unsigned b)
{return fail_byte?SOX_EOF:lsx_writeb(f,b);}
static int qword_io(sox_format_t *f,uint64_t b)
{return fail_qword?SOX_EOF:lsx_writeqw(f,b);}
#define lsx_write_b_buf audio
#define lsx_seeki seek_io
#define lsx_flush flush_io
#define lsx_writeb byte_io
#define lsx_writeqw qword_io
#define lsx_dsf_format_fn w4_test_dsf_format_fn
#define lsx_dsf_read_packed w4_test_dsf_read_packed
#define lsx_dsf_write_packed w4_test_dsf_write_packed
#define lsx_dsdiff_format_fn w4_test_dsdiff_format_fn
#define lsx_wsd_format_fn w4_test_wsd_format_fn
#define lsx_dff_read_packed w4_test_dff_read_packed
#define lsx_dff_dst_failed w4_test_dff_dst_failed
#define lsx_dff_write_packed w4_test_dff_write_packed
#include "../../src/dsf.c"
#include "../../src/dsdiff.c"
#undef lsx_write_b_buf
#undef lsx_seeki
#undef lsx_flush
#undef lsx_writeb
#undef lsx_writeqw
#undef lsx_dsf_format_fn
#undef lsx_dsf_read_packed
#undef lsx_dsf_write_packed
#undef lsx_dsdiff_format_fn
#undef lsx_wsd_format_fn
#undef lsx_dff_read_packed
#undef lsx_dff_write_packed

#define CHECK(x) do {++checks;if (!(x)){fprintf(stderr,"FAIL case %u line %d: %s\n",cases,__LINE__,#x);return 1;}} while(0)

typedef struct {sox_format_t ft;struct dsf dsf;struct dsdiff dff;} writer;
static int open_writer(writer *w,int dsf,unsigned ch)
{
  memset(w,0,sizeof(*w));w->ft.fp=tmpfile();CHECK(w->ft.fp);
  w->ft.filename=(char *)"W4-test";w->ft.mode='w';w->ft.seekable=sox_true;
  w->ft.signal.channels=ch;w->ft.signal.rate=2822400;w->ft.signal.precision=1;
  w->ft.encoding.encoding=SOX_ENCODING_DSD;w->ft.encoding.bits_per_sample=1;
  w->ft.encoding.reverse_bytes=(dsf?MACHINE_IS_BIGENDIAN:!MACHINE_IS_BIGENDIAN)?sox_option_yes:sox_option_no;
  w->ft.priv=dsf?(void *)&w->dsf:(void *)&w->dff;
  w->ft.handler=dsf?*w4_test_dsf_format_fn():*w4_test_dsdiff_format_fn();
  CHECK(w->ft.handler.startwrite(&w->ft)==SOX_SUCCESS);
  return 0;
}
static unsigned bit_at(size_t f,unsigned c,unsigned seed)
{
  /* Include whole zero byte groups to exercise sparse-write behavior. */
  uint32_t x=(uint32_t)f*UINT32_C(2654435761)^(c+1)*UINT32_C(2246822519)^seed;
  return ((f/8)%17)!=0 && ((x^(x>>13)^(x>>21))&1u);
}
static int compare_state(writer *a,writer *b,int dsf,int before_close)
{
  CHECK(a->ft.olength==b->ft.olength && a->ft.tell_off==b->ft.tell_off &&
        a->ft.last_byte_was_zero==b->ft.last_byte_was_zero && a->ft.sox_errno==b->ft.sox_errno);
  if (dsf) {
    CHECK(a->dsf.scount==b->dsf.scount && a->dsf.bit_pos==b->dsf.bit_pos &&
          a->dsf.block_pos==b->dsf.block_pos && a->dsf.write_failed==b->dsf.write_failed);
    if (before_close) CHECK(!memcmp(a->dsf.block,b->dsf.block,a->dsf.chan_num*a->dsf.block_size));
  } else {
    CHECK(a->dff.data_size==b->dff.data_size && a->dff.bit_pos==b->dff.bit_pos && a->dff.write_error==b->dff.write_error);
    if (before_close) CHECK(!memcmp(a->dff.buf,b->dff.buf,a->ft.signal.channels));
  }
  return 0;
}
static int compare_file(writer *a,writer *b)
{
  uint8_t x[4096],y[4096];size_t nx,ny;
  CHECK(!fflush(a->ft.fp) && !fflush(b->ft.fp));
  CHECK(!fseeko(a->ft.fp,0,SEEK_SET) && !fseeko(b->ft.fp,0,SEEK_SET));
  do {nx=fread(x,1,sizeof x,a->ft.fp);ny=fread(y,1,sizeof y,b->ft.fp);CHECK(nx==ny && !memcmp(x,y,nx));}while(nx);
  CHECK(!ferror(a->ft.fp) && !ferror(b->ft.fp));
  return 0;
}
static int write_match(writer *a,writer *b,int dsf,unsigned ch,size_t frames,
    unsigned offset,int msb,int planar,unsigned seed)
{
  size_t bytes=(offset+frames+7)/8,extent=bytes*ch;
  sox_sample_t *signs=malloc(frames*ch*sizeof(*signs));uint8_t *data=malloc(extent);
  sox_dsd_packed_block_t d;size_t f,ra,rb;unsigned c;
  CHECK(frames && signs && data);memset(data,0xff,extent); /* poison unused bits */
  sox_dsd_packed_block_init(&d);d.data=data;d.bytes=extent;d.channels=ch;d.frames=frames;
  d.bit_offset=offset;d.last_valid_bits=(unsigned)((offset+frames-1)%8+1);
  d.bit_order=msb?SOX_DSD_PACKED_MSB:SOX_DSD_PACKED_LSB;
  d.channel_stride=planar?bytes:1;d.byte_stride=planar?1:ch;
  CHECK(lsx_dsd_packed_validate(&d));
  for(f=0;f<frames;++f)for(c=0;c<ch;++c){
    size_t bit=f+offset,idx=c*d.channel_stride+bit/8*d.byte_stride;
    uint8_t mask=(uint8_t)(1u<<(msb?7-(bit&7):bit&7));unsigned v=bit_at(f,c,seed);
    signs[f*ch+c]=v?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    if(!v)data[idx]&=(uint8_t)~mask;
  }
  ra=sox_write(&a->ft,signs,frames*ch);
  rb=dsf?w4_test_dsf_write_packed(&b->ft,&d):w4_test_dff_write_packed(&b->ft,&d);
  b->ft.olength+=rb;
  CHECK(ra==rb);CHECK((ra==frames*ch)==(rb==frames*ch));
  CHECK(!compare_state(a,b,dsf,1));
  free(signs);free(data);return 0;
}
static int fixture(int dsf,unsigned ch,unsigned pre,size_t body,unsigned offset,
    int msb,int planar,uint64_t fail,int close_fault)
{
  writer a,b;int ra,rb;uint64_t base;
  ++cases;cutoff=UINT64_MAX;fail_seek=fail_flush=fail_byte=fail_qword=0;
  CHECK(!open_writer(&a,dsf,ch) && !open_writer(&b,dsf,ch));base=a.ft.tell_off;
  if(pre)CHECK(!write_match(&a,&b,dsf,ch,pre,7,!msb,!planar,31));
  if(fail!=UINT64_MAX)cutoff=base+fail;
  CHECK(!write_match(&a,&b,dsf,ch,body,offset,msb,planar,17));
  if(fail==UINT64_MAX && !close_fault)
    CHECK(!write_match(&a,&b,dsf,ch,11,3,!msb,planar,91));
  else if(fail!=UINT64_MAX) /* a failed payload must stay sticky */
    CHECK(!write_match(&a,&b,dsf,ch,9,0,msb,planar,99));
  if(close_fault==1)fail_seek=1;
  if(close_fault==2)fail_flush=1;
  if(close_fault==3)fail_qword=1;
  if(close_fault==4)cutoff=a.ft.tell_off;
  if(close_fault==5)fail_byte=1;
  ra=a.ft.handler.stopwrite(&a.ft);rb=b.ft.handler.stopwrite(&b.ft);
  CHECK(ra==rb);if(fail!=UINT64_MAX || close_fault)CHECK(ra!=SOX_SUCCESS);
  CHECK(!compare_state(&a,&b,dsf,0));CHECK(!compare_file(&a,&b));
  CHECK(!fclose(a.ft.fp) && !fclose(b.ft.fp));return 0;
}

/* Test actual private dispatch, descriptor rejection, olength and complete
 * finalization separately from the test-symbol-isolated handler probes. */
static int dispatch(const char *dir,int dsf,unsigned ch)
{
  sox_signalinfo_t sig={2822400,ch,1,0,NULL};sox_encodinginfo_t enc={0};
  sox_format_t *a,*b;sox_dsd_packed_block_t d,bad;uint8_t data[128];sox_sample_t signs[1024];
  char pa[4096],pb[4096];size_t f;unsigned c;FILE *fa,*fb;int ca,cb;
  const char *ext=dsf?"dsf":"dff";enc.encoding=SOX_ENCODING_DSD;enc.bits_per_sample=1;
  snprintf(pa,sizeof pa,"%s/dispatch-%s-%u-a.%s",dir,ext,ch,ext);
  snprintf(pb,sizeof pb,"%s/dispatch-%s-%u-b.%s",dir,ext,ch,ext);
  a=sox_open_write(pa,&sig,&enc,ext,NULL,NULL);b=sox_open_write(pb,&sig,&enc,ext,NULL,NULL);
  CHECK(a && b);CHECK(lsx_dsd_packed_write_supported(b));
  sox_dsd_packed_block_init(&d);d.data=data;d.bytes=sizeof data;d.channels=ch;d.frames=13;
  d.bit_offset=1;d.last_valid_bits=6;d.channel_stride=2;d.byte_stride=1;d.bit_order=SOX_DSD_PACKED_MSB;
  memset(data,0,sizeof data);for(f=0;f<d.frames;++f)for(c=0;c<ch;++c){
    unsigned v=bit_at(f,c,9);size_t bit=f+1;if(v)data[c*2+bit/8]|=1u<<(7-(bit&7));
    signs[f*ch+c]=v?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
  }
  CHECK(lsx_dsd_packed_validate(&d));
  bad=d;bad.bytes=1;CHECK(!lsx_dsd_write_packed(b,&bad) && !b->olength);
  bad=d;bad.channels=ch+1;CHECK(!lsx_dsd_write_packed(b,&bad) && !b->olength);
  bad=d;bad.frames=SIZE_MAX;CHECK(!lsx_dsd_write_packed(b,&bad) && !b->olength);
  bad=d;bad.last_valid_bits=5;CHECK(!lsx_dsd_write_packed(b,&bad) && !b->olength);
  {sox_format_t fake=*b;fake.handler.stopwrite=NULL;CHECK(!lsx_dsd_packed_write_supported(&fake) && !lsx_dsd_write_packed(&fake,&d));}
  CHECK(sox_write(a,signs,d.frames*ch)==d.frames*ch);
  CHECK(lsx_dsd_write_packed(b,&d)==d.frames*ch && a->olength==b->olength);
  CHECK(sox_close(a)==SOX_SUCCESS && sox_close(b)==SOX_SUCCESS);
  fa=fopen(pa,"rb");fb=fopen(pb,"rb");CHECK(fa && fb);
  do {ca=fgetc(fa);cb=fgetc(fb);CHECK(ca==cb);}while(ca!=EOF);
  CHECK(!ferror(fa) && !ferror(fb));CHECK(!fclose(fa) && !fclose(fb));return 0;
}
int main(int argc,char **argv)
{
  unsigned dsf,ch,pre,off,order,layout;size_t i;
  CHECK(argc==2 && sox_init()==SOX_SUCCESS);
  for(dsf=0;dsf<2;++dsf)for(ch=1;ch<=(dsf?6:8);++ch)
    for(pre=0;pre<8;++pre)for(off=0;off<8;++off)for(order=0;order<2;++order)for(layout=0;layout<2;++layout)
      CHECK(!fixture(dsf,ch,pre,17+(pre+off)%8,off,order,layout,UINT64_MAX,0));
  /* DSF single call spans two full 4096-byte/channel blocks; fail at exact
   * byte offsets of the second flush, including its last byte. */
  for(ch=1;ch<=6;++ch){uint64_t block=4096u*ch;
    for(i=0;i<4;++i){uint64_t f=block+(i==0?0:i==1?1:i==2?block/2:block-1);
      CHECK(!fixture(1,ch,0,65536,0,1,1,f,0));}
    CHECK(!fixture(1,ch,32765,3,2,0,0,block-1,0));
  }
  /* DFF failure completing a pending partial byte, later complete groups,
   * and the last requested bit, including partial channel-byte writes. */
  for(ch=1;ch<=8;++ch)for(pre=0;pre<=7;++pre)for(i=0;i<3u*ch;++i)
    CHECK(!fixture(0,ch,pre,24-pre,3,1,1,i,0));
  for(dsf=0;dsf<2;++dsf){
    CHECK(!fixture(dsf,2,3,9,1,1,1,UINT64_MAX,1));
    CHECK(!fixture(dsf,2,3,9,1,1,1,UINT64_MAX,3));
    CHECK(!fixture(dsf,2,3,9,1,1,1,UINT64_MAX,4));
  }
  CHECK(!fixture(0,1,0,8,0,1,1,UINT64_MAX,2));
  CHECK(!fixture(0,1,0,8,0,1,1,UINT64_MAX,5));
  CHECK(!dispatch(argv[1],1,1));CHECK(!dispatch(argv[1],1,2));
  CHECK(!dispatch(argv[1],0,3));CHECK(!dispatch(argv[1],0,8));
  CHECK(sox_quit()==SOX_SUCCESS);
  printf("{\"fixtures\":%u,\"checks\":%u,\"status\":\"pass\"}\n",cases,checks);
  return 0;
}
