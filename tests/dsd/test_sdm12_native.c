/* Exercise the production stream adapter with binary64 fixtures, preserving
 * the complete state for independent comparison with the frozen reference. */
#include "dsd_sdm12.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <fenv.h>
#include <inttypes.h>
#define REQUIRE(x) do {if (!(x)) {fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); goto fail;}} while(0)
static int negative(void)
{
  lsx_sdm12_stream *p=NULL; double x=NAN; int8_t out; size_t n=1; unsigned i; double samples[64]={0}; int8_t block[64]; BeamState state;
  REQUIRE(lsx_sdm12_stream_create(2,0,0,1,0,&p)==BEAM_ARGUMENT && !p);
  REQUIRE(lsx_sdm12_stream_create(0,4,0,1,0,&p)==BEAM_ARGUMENT && !p);
  REQUIRE(lsx_sdm12_stream_create(0,0,1,1,0,&p)==BEAM_ARGUMENT && !p);
  for(i=0;i<64;i++) {
    REQUIRE(!lsx_sdm12_stream_create(0,0,0,1,0,&p));
    x=i%3==0?NAN:i%3==1?INFINITY:.500001;
    n=1; REQUIRE(lsx_sdm12_stream_push(p,&x,&n)==BEAM_INPUT && !n);
    n=1; REQUIRE(lsx_sdm12_stream_read(p,&out,&n)==BEAM_INPUT && !n);
    REQUIRE(lsx_sdm12_stream_end(p,NULL)==BEAM_INPUT);
    lsx_sdm12_stream_destroy(p);p=NULL;
    REQUIRE(!lsx_sdm12_stream_create(1,0,0,1,0,&p));
    REQUIRE(!lsx_sdm12_stream_end(p,NULL));REQUIRE(!lsx_sdm12_stream_end(p,NULL));
    n=1;REQUIRE(!lsx_sdm12_stream_read(p,&out,&n) && !n && lsx_sdm12_stream_done(p));
    lsx_sdm12_stream_destroy(p);p=NULL;
    REQUIRE(!lsx_sdm12_stream_create(1,0,0,1,0,&p));
    n=64; REQUIRE(!lsx_sdm12_stream_push(p,samples,&n) && n==64);
    REQUIRE(!lsx_sdm12_stream_end(p,NULL));
    n=64; REQUIRE(!lsx_sdm12_stream_read(p,block,&n) && n==64 && lsx_sdm12_stream_done(p));
    REQUIRE(!lsx_sdm12_stream_state(p,&state));
    n=1; REQUIRE(lsx_sdm12_stream_push(p,samples,&n)==BEAM_ARGUMENT && !n);
    lsx_sdm12_stream_destroy(p);p=NULL;
  }
  return 0;
fail: lsx_sdm12_stream_destroy(p);return 1;
}
static uint32_t rng(uint32_t *seed) {*seed=*seed*1664525u+1013904223u;return *seed;}
int main(int argc,char **argv)
{
  lsx_sdm12_stream *p=NULL; BeamState state; FILE *in=NULL,*out=NULL,*st=NULL;
  double *x=NULL;int8_t bits[LSX_SDM12_BLOCK];size_t n,read_n,consumed=0,emitted=0;unsigned lo,hi;
  uint64_t calls;uint32_t seed;int rc=1;
  if(argc==2 && !strcmp(argv[1],"--negative"))return negative();
  if(argc!=10) {fprintf(stderr,"input output state samples controller workers scalar seed continuation\n");return 2;}
  n=(size_t)strtoull(argv[4],NULL,10);seed=(uint32_t)strtoul(argv[8],NULL,10);
  REQUIRE(n<=SIZE_MAX/sizeof(double)-LSX_SDM12_LOOKAHEAD);
  REQUIRE((x=malloc((n+LSX_SDM12_LOOKAHEAD)*sizeof(*x)))!=NULL);
  REQUIRE((in=fopen(argv[1],"rb")) && (out=fopen(argv[2],"wb")) && (st=fopen(argv[3],"wb")));
  read_n=n+(atoi(argv[9])?LSX_SDM12_LOOKAHEAD:0);
  REQUIRE(fread(x,sizeof(*x),read_n,in)==read_n && fgetc(in)==EOF && !ferror(in));
  REQUIRE(!lsx_sdm12_stream_create((unsigned)atoi(argv[5]),(unsigned)atoi(argv[6]),0,1,atoi(argv[7]),&p));
  while(consumed<n) {
    size_t push=seed?1+rng(&seed)%((LSX_SDM12_BLOCK*2)+7):n-consumed;
    size_t pull=seed?1+rng(&seed)%sizeof(bits):sizeof(bits);
    if(push>n-consumed)push=n-consumed;
    REQUIRE(!lsx_sdm12_stream_push(p,x+consumed,&push));consumed+=push;
    REQUIRE(!lsx_sdm12_stream_read(p,bits,&pull));REQUIRE(fwrite(bits,1,pull,out)==pull);emitted+=pull;
    REQUIRE(push || pull);
  }
  REQUIRE(!lsx_sdm12_stream_end(p,atoi(argv[9])?x+n:NULL));
  while(!lsx_sdm12_stream_done(p)) {
    size_t pull=seed?1+rng(&seed)%sizeof(bits):sizeof(bits);
    REQUIRE(!lsx_sdm12_stream_read(p,bits,&pull));REQUIRE(pull || lsx_sdm12_stream_done(p));
    REQUIRE(fwrite(bits,1,pull,out)==pull);emitted+=pull;
  }
  REQUIRE(emitted==n && !lsx_sdm12_stream_state(p,&state));
  REQUIRE(fwrite(&state,1,sizeof(state),st)==sizeof(state));
  lsx_sdm12_stream_workers(p,&lo,&hi,&calls);
  printf("%s %u %u %"PRIu64"\n",lsx_sdm12_stream_backend(p),lo,hi,calls);
  REQUIRE(!fflush(out) && !fflush(st));rc=0;
fail: if(in)fclose(in);if(out && fclose(out))rc=1;if(st && fclose(st))rc=1;
  free(x);lsx_sdm12_stream_destroy(p);return rc;
}
