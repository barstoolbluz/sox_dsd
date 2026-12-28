/* Standalone parity probe: same API both SoX PCM routes share. Emits
 * MSB-first packed decisions (zero-filled unused bits in the final byte). */
#define _POSIX_C_SOURCE 200809L
#include "dsd_sdm512.h"
#include <errno.h>
#include <fenv.h>
#include <math.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define RATE UINT64_C(22579200)
#define QTR (RATE/4)
static double now(void){struct timespec t;clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t);return t.tv_sec+1e-9*t.tv_nsec;}
/* Compare EOF prefix against an explicitly zero-extended block; also
 * exercise failed-block atomicity and floating-point admission. */
#define REQUIRE(x) do {if(!(x)){fprintf(stderr,"self-test line %d: %s\n",__LINE__,#x);return 1;}} while(0)
static int self_test(void)
{
  lsx_sdm512 p,q;int rc=lsx_sdm512_init(&p);
  if(rc==LSX_SDM512_ARGUMENT)return 77;
  REQUIRE(rc==0);
  double x[96]={0};int8_t a[96],b[96];size_t n;
  for(size_t tail=1;tail<96;tail++){
    REQUIRE(lsx_sdm512_init(&p)==0 && lsx_sdm512_init(&q)==0);
    for(size_t i=0;i<96;i++)x[i]=i<tail?((int)(i%17)-8)*0x1p-6:0.;
    REQUIRE(lsx_sdm512_push(&p,x,tail)==0 && lsx_sdm512_end(&p)==0);
    REQUIRE(lsx_sdm512_push(&q,x,96)==0 && lsx_sdm512_end(&q)==0);
    n=96;REQUIRE(lsx_sdm512_read(&p,a,&n)==0 && n==tail && lsx_sdm512_done(&p));
    n=96;REQUIRE(lsx_sdm512_read(&q,b,&n)==0 && n==96 && lsx_sdm512_done(&q));
    REQUIRE(!memcmp(a,b,tail) && p.state.samples==tail && q.state.samples==96);
    /* Recompute the committed state independently using the selected
     * commit function directly, not a padded final state. */
    lsx_sdm512_state expected={0};uint64_t chosen[2]={0};int8_t verify[96];
    for(size_t i=0;i<tail;i++)if(b[i]>0)chosen[i/64]|=UINT64_C(1)<<(i%64);
    REQUIRE(q.commit(&expected,x,chosen,tail,verify)==0);
    REQUIRE(!memcmp(expected.z,p.state.z,sizeof expected.z) && expected.history==p.state.history && expected.samples==p.state.samples);
  }
  REQUIRE(lsx_sdm512_init(&p)==0 && lsx_sdm512_end(&p)==0 && lsx_sdm512_done(&p) && p.state.samples==0);
  REQUIRE(lsx_sdm512_init(&p)==0);memset(x,0,sizeof x);
  REQUIRE(lsx_sdm512_push(&p,x,96)==0);n=96;REQUIRE(lsx_sdm512_read(&p,a,&n)==0 && n==96);
  lsx_sdm512_state prior=p.state;x[37]=nextafter(.5,1.);
  REQUIRE(lsx_sdm512_push(&p,x,96)==LSX_SDM512_INPUT);
  REQUIRE(!memcmp(p.state.z,prior.z,sizeof prior.z) && p.state.samples==prior.samples && p.state.history==prior.history);
  n=96;REQUIRE(lsx_sdm512_read(&p,a,&n)==LSX_SDM512_INPUT && n==0);
  REQUIRE(lsx_sdm512_end(&p)==LSX_SDM512_INPUT);
  REQUIRE(lsx_sdm512_init(&p)==0);x[37]=NAN;
  REQUIRE(lsx_sdm512_push(&p,x,96)==LSX_SDM512_INPUT && p.state.samples==0);
  REQUIRE(fesetround(FE_DOWNWARD)==0);rc=lsx_sdm512_init(&p);REQUIRE(fesetround(FE_TONEAREST)==0 && rc==LSX_SDM512_FP);
  puts("PASS EOF all 95 remainders, empty stream, input failure atomicity, FP admission");return 0;
}
int main(int argc,char **argv)
{
  if(argc==2&&!strcmp(argv[1],"--self-test"))return self_test();
  if(argc!=15){fprintf(stderr,"usage: driver start count output state-in|- quarter|- dc hz1 amp1 hz2 amp2 hz3 amp3 irregular tail-zero-from|-\n");return 2;}
  uint64_t start=strtoull(argv[1],0,10),count=strtoull(argv[2],0,10),zero_from=!strcmp(argv[14],"-")?UINT64_MAX:strtoull(argv[14],0,10);
  lsx_sdm512 p;int rc=lsx_sdm512_init(&p);if(rc){fprintf(stderr,"backend: %s\n",lsx_sdm512_status_reason(rc));return 2;}
  p.state.samples=start;
  if(strcmp(argv[4],"-")){
    FILE *f=fopen(argv[4],"r");if(!f)return 2;
    for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",&p.state.z[j])!=1)return 2;
    if(fscanf(f,"%" SCNu32,&p.state.history)!=1||fclose(f))return 2;
  }else if(start)return 2;
  double dc=strtod(argv[6],0),amp[3],*quarter=NULL;unsigned hz[3];
  for(unsigned j=0;j<3;j++){hz[j]=(unsigned)strtoul(argv[7+2*j],0,10);amp[j]=strtod(argv[8+2*j],0);}
  if(strcmp(argv[5],"-")){
    FILE *f=fopen(argv[5],"rb");quarter=malloc((QTR+1)*sizeof *quarter);
    if(!f||!quarter||fread(quarter,sizeof *quarter,QTR+1,f)!=QTR+1||fclose(f))return 2;
  }
  FILE *out=fopen(argv[3],"wbx");if(!out)return 2;
  double cpu=now();uint64_t used=0,produced=0;unsigned byte=0,nb=0;int irregular=atoi(argv[13]);
  unsigned char packed[8192];size_t packed_n=0;
  while(!rc&&!lsx_sdm512_done(&p)){
    int8_t bits[96];size_t got=irregular?1+(produced*17+11)%96:96;
    rc=lsx_sdm512_read(&p,bits,&got);if(rc)break;
    for(size_t j=0;j<got;j++){
      byte=(byte<<1)|(bits[j]>0);nb++;produced++;
      if(nb==8){packed[packed_n++]=(unsigned char)byte;nb=byte=0;if(packed_n==sizeof packed){if(fwrite(packed,1,packed_n,out)!=packed_n)return 2;packed_n=0;}}
    }
    if(got)continue;
    if(used==count){rc=lsx_sdm512_end(&p);continue;}
    size_t n=lsx_sdm512_space(&p);if(!n)return 2;
    if(irregular){size_t limit=1+(used*29+7)%96;if(n>limit)n=limit;}
    if(n>count-used)n=(size_t)(count-used);
    double x[96];
    for(size_t i=0;i<n;i++){
      uint64_t pos=start+used+i;x[i]=dc;
      for(unsigned j=0;j<3;j++)if(hz[j]){
        unsigned k=(unsigned)((pos%RATE)*hz[j]%RATE),t=k%(RATE/2);
        double v=quarter[t<=QTR?t:RATE/2-t];if(k>=RATE/2)v=-v;
        x[i]=x[i]+amp[j]*v;
      }
      if(used+i>=zero_from)x[i]=0.;
    }
    rc=lsx_sdm512_push(&p,x,n);used+=n;
  }
  if(nb)packed[packed_n++]=(unsigned char)(byte<<(8-nb));
  if(fwrite(packed,1,packed_n,out)!=packed_n||fclose(out))return 2;
  printf("{\"backend\":\"%s\",\"samples\":%" PRIu64 ",\"produced\":%" PRIu64 ",\"nodes\":%" PRIu64 ",\"history\":%" PRIu32 ",\"status\":%d,\"failed_depth\":%u,\"cpu_s\":%.9g,\"state\":[",p.backend,p.state.samples,produced,p.nodes,p.state.history,rc,p.failed_depth,now()-cpu);
  for(unsigned j=0;j<8;j++)printf("%s\"%a\"",j?",":"",p.state.z[j]);
  puts("]}");
  free(quarter);return rc?10:0;
}
