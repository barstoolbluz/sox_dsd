/* R7 P35 strict64 paced contract probe, no production hooks.
 * Run in a fresh case directory; capture all public bits and admitted words. */
#include "sox_i.h"
#include "dsd_f64.h"
#include "dsd_packed.h"
#include "pcmdsd.h"
#include <inttypes.h>
#include <fenv.h>
#define C(x) do{if(!(x)){fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 3;}}while(0)
typedef struct {FILE*f;uint64_t n;int bad;} trace;
static void admit(void *opaque,const double *v,size_t n) {
 trace *a=opaque; if(fwrite(v,sizeof(*v),n,a->f)!=n)a->bad=1; a->n+=n;
}
static uint64_t checks,calls,zero_drains,partial;
static int record(lsx_dsd_f64_encoder *e,FILE*f,const sox_sample_t *out,const sox_dsd_packed_block_t *b,size_t m,int packed) {
 uint8_t signs[512*64];size_t k=0;
 if(packed && m && (!lsx_dsd_packed_validate(b)||b->frames!=m||b->channels!=e->channels))return 0;
 if(packed && !m && (b->data||b->frames||b->bytes))return 0;
 for(size_t j=0;j<m;j++)for(unsigned c=0;c<e->channels;c++)
   signs[k++]=packed?lsx_dsd_packed_bit(b,j,c):(out[j*e->channels+c]>0);
 return fwrite(signs,1,k,f)==k;
}
int main(int argc,char**argv) {
 C(argc==8 && sox_init()==SOX_SUCCESS);
 uint32_t src=atoi(argv[1]),dst=atoi(argv[2]);unsigned ch=atoi(argv[3]),sched=atoi(argv[4]),packed=atoi(argv[5]),fail=atoi(argv[6]);
 size_t total=atoi(argv[7]);C(ch&&ch<=64&&sched<=2&&packed<=1&&fail<=5&&total>0);
 lsx_dsd_f64_encoder e={0};sox_dsd_packed_block_t b;double in[256*64];sox_sample_t out[512*64];
 trace a[64]={0};FILE*f=fopen("bits","wb");C(f);
 C(lsx_dsd_f64_encode_init(&e,src,dst,ch,.5,1.,false)==SOX_DSD_OK);
 if(packed)C(lsx_dsd_f64_encode_packed_supported(&e));
 for(unsigned c=0;c<ch;c++){char n[32];snprintf(n,sizeof(n),"admitted-%u",c);a[c].f=fopen(n,"wb");C(a[c].f);lsx_pcmdsd_observe_admitted(e.channel[c],admit,&a[c]);}
 uint64_t gen=0,published=0,expected;int rejected=0;
 while(gen<total) {
  size_t group=sched==1?113:256;if(group>total-gen)group=total-gen;
  for(size_t j=0;j<group;j++)for(unsigned c=0;c<ch;c++)in[j*ch+c]=((int)(((gen+j)*(37+c*4)+c*7)%101)-50)*0x1p-12;
  if((fail==1||fail==2)&&gen+group==total)in[group*ch-1]=fail==1?NAN:INFINITY;
  size_t off=0;
  do{
   size_t offered=group-off,n=offered,cap=sched==0?512:sched==1?((calls%4==0)?17:511):((calls%11==0)?1:257),m=cap;
   uint64_t before=e.source_frames,prior=e.encoded_frames;C(before==gen+off&&prior==published);
   /* A zero-output-capacity call must never inspect admission or alter counts. */
   if(calls%29==0){size_t zn=n,zm=0;sox_dsd_status_t z=packed?lsx_dsd_f64_encode_process_owned_packed(&e,NULL,&zn,gen,off,&b,&zm):lsx_dsd_f64_encode_process_owned(&e,NULL,&zn,gen,off,NULL,&zm);C(z==SOX_DSD_NEED_OUTPUT&&!zn&&!zm&&e.source_frames==before&&e.encoded_frames==prior);if(packed)C(!b.data&&!b.frames&&!b.bytes);}
   /* Once a suffix is retained, inconsistent generation or early EOF must be sticky. */
   if(e.owned_frames && (fail==3||fail==4||fail==5)){
    C(off<group);
    if(fail==3){if(packed) C(lsx_dsd_f64_encode_process_owned_packed(&e,in+off*ch,&n,gen+1,off,&b,&m)==SOX_DSD_BAD_ARGUMENT);else C(lsx_dsd_f64_encode_process_owned(&e,in+off*ch,&n,gen+1,off,out,&m)==SOX_DSD_BAD_ARGUMENT);C(!n&&!m);}
    else if(fail==4){if(packed) C(lsx_dsd_f64_encode_finish_packed(&e,&b,&m)==SOX_DSD_BAD_ARGUMENT);else C(lsx_dsd_f64_encode_finish(&e,out,&m)==SOX_DSD_BAD_ARGUMENT);C(!m);}
    else {C(fesetround(FE_DOWNWARD)==0);if(packed) C(lsx_dsd_f64_encode_process_owned_packed(&e,in+off*ch,&n,gen,off,&b,&m)==SOX_DSD_UNSUPPORTED);else C(lsx_dsd_f64_encode_process_owned(&e,in+off*ch,&n,gen,off,out,&m)==SOX_DSD_UNSUPPORTED);C(fesetround(FE_TONEAREST)==0&&!n&&!m);}
    rejected=1;C(e.source_frames==before&&e.encoded_frames==prior);goto terminal;
   }
   sox_dsd_status_t s=packed?lsx_dsd_f64_encode_process_owned_packed(&e,in+off*ch,&n,gen,off,&b,&m):lsx_dsd_f64_encode_process_owned(&e,in+off*ch,&n,gen,off,out,&m);
   calls++;
   if(s!=SOX_DSD_NEED_INPUT&&s!=SOX_DSD_NEED_OUTPUT){
    C((fail==1||fail==2)&&gen+group==total&&off==0&&s==SOX_DSD_NUMERIC_ERROR&&!n&&!m&&e.source_frames==before&&e.encoded_frames==prior);rejected=1;goto terminal;
   }
   C(n<=offered&&m<=cap&&(n||m)&&e.source_frames==before+n&&e.encoded_frames==prior+m);
   C(record(&e,f,out,&b,m,packed));if(!n&&m)zero_drains++;if(n&&n<offered)partial++;
   off+=n;published+=m; checks++;
   C(e.owned_frames== (off==group?0:group));C(e.owned_at==(off==group?0:off));
  }while(off<group);
  gen+=group;
 }
 C(!fail);{size_t m=0;C((packed?lsx_dsd_f64_encode_finish_packed(&e,&b,&m):lsx_dsd_f64_encode_finish(&e,out,&m))==SOX_DSD_NEED_OUTPUT&&!m&&e.finishing);}
 for(;;){size_t m=sched==0?512:sched==1?127:257;uint64_t before=e.encoded_frames;
  sox_dsd_status_t s=packed?lsx_dsd_f64_encode_finish_packed(&e,&b,&m):lsx_dsd_f64_encode_finish(&e,out,&m);
  C((s==SOX_DSD_DONE||s==SOX_DSD_NEED_OUTPUT)&&e.encoded_frames==before+m);C(record(&e,f,out,&b,m,packed));published+=m;calls++;
  if(s==SOX_DSD_DONE)break;C(m>0);
 }
 /* independent integer oracle, fixture sizes deliberately far below overflow */
 expected=((uint64_t)total*dst+src/2)/src;C(published==expected&&e.source_frames==total&&e.encoded_frames==expected);
 {size_t m=512;C((packed?lsx_dsd_f64_encode_finish_packed(&e,&b,&m):lsx_dsd_f64_encode_finish(&e,out,&m))==SOX_DSD_DONE&&!m);}
terminal:
 C(rejected==(fail!=0));if(rejected){size_t n=1,m=512;sox_dsd_status_t err=e.error;C(err!=SOX_DSD_OK);
 C((packed?lsx_dsd_f64_encode_process_owned_packed(&e,in,&n,0,0,&b,&m):lsx_dsd_f64_encode_process_owned(&e,in,&n,0,0,out,&m))==err&&!n&&!m);
 m=512;C((packed?lsx_dsd_f64_encode_finish_packed(&e,&b,&m):lsx_dsd_f64_encode_finish(&e,out,&m))==err&&!m);
 if(packed)C(!b.data&&!b.frames&&!b.bytes);}
 for(unsigned c=0;c<ch;c++){lsx_pcmdsd_report r;C(!a[c].bad&&!fclose(a[c].f));C(lsx_pcmdsd_report_get(e.channel[c],&r)==SOX_DSD_OK);if(!rejected)C(a[c].n==published&&r.input_frames==e.source_frames&&r.committed_frames==published);
 printf("channel %u admitted %"PRIu64" input %"PRIu64" committed %"PRIu64" peak %a failure %d recovery %"PRIu64" %"PRIu64"\n",c,a[c].n,r.input_frames,r.committed_frames,r.peak,r.failure,r.recovery_entries,r.recovery_steps);}
 C(!fclose(f));printf("source %"PRIu64" published %"PRIu64" calls %"PRIu64" partial %"PRIu64" zero_drains %"PRIu64" error %d checks %"PRIu64"\n",e.source_frames,published,calls,partial,zero_drains,e.error,checks);
 lsx_dsd_f64_encode_destroy(&e);C(sox_quit()==SOX_SUCCESS);return 0;
}
