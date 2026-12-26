/* Legacy effect allocation ownership. Include the actual rate implementation
 * to inspect immutable coefficient pointers; run real effect flow and drain. */
#include "sox_i.h"
#include "pcmdsd.h"
#include "rate.c"
#include <inttypes.h>
#ifdef HAVE_OPENMP
#include <omp.h>
#endif
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
enum {LANES=4,FRAMES=1024,BLOCK=512};
static unsigned banks[2],creates[2],clones[2];
static const void *first[2];
static void check_bank(lsx_rate_f64_t *ctx,int clone)
{
  unsigned role=ctx->output_hz==88200?0:1;
  const void *bank=ctx->shared.dft_filter[0].coefs;
  if(!bank)bank=ctx->shared.poly_fir_coefs;
  if(!bank)abort();
  if(!clone){++creates[role];if(banks[role]%LANES==0)first[role]=bank;}
  else ++clones[role];
  if(bank!=first[role] && clone)abort();
  ++banks[role];
}
sox_dsd_status_t __wrap_lsx_rate_f64_create_legacy_effect(const lsx_rate_f64_config *cfg,lsx_rate_f64_t **out)
{
  sox_dsd_status_t rc=lsx_rate_f64_create_legacy_effect(cfg,out);
  if(rc==SOX_DSD_OK)check_bank(*out,0);
  return rc;
}
sox_dsd_status_t __wrap_lsx_rate_f64_clone_pristine(const lsx_rate_f64_t *donor,lsx_rate_f64_t **out)
{
  sox_dsd_status_t rc=lsx_rate_f64_clone_pristine(donor,out);
  if(rc==SOX_DSD_OK)check_bank(*out,1);
  return rc;
}
int main(int argc,char **argv)
{
  C(argc==3 || argc==4);int scan=atoi(argv[1]),threaded=argc==4;
#ifndef HAVE_OPENMP
  C(!threaded);
#endif
  sox_effect_t e[LANES]={0};lsx_pcmdsd_private p[LANES]={0};
  sox_sample_t input[LANES][FRAMES],out[LANES][BLOCK];
  sox_globals.use_threads=threaded;
  FILE *f=fopen(argv[2],"wb");C(f);
  for(unsigned c=0;c<LANES;++c){
    e[c].priv=&p[c];e[c].flow=c;e[c].flows=LANES;e[c].in_signal.rate=44100;e[c].in_signal.channels=LANES;
    p[c].options.rate_hz=2822400;p[c].options.reference=LSX_DSD_REF_PCM;
    p[c].options.encode=LSX_DSD_ENCODE_MASTERING;p[c].options.clip=LSX_DSD_CLIP_ERROR;
    p[c].options.headroom=scan?LSX_DSD_HEADROOM_AUTO:LSX_DSD_HEADROOM_NONE;
    C(lsx_pcmdsd_start(e+c)==SOX_SUCCESS);
    for(unsigned i=0;i<FRAMES;++i)input[c][i]=((int)((i*13+c*17)%31)-15)*1000000;
  }
  size_t used=0,produced=0;
  while(used<FRAMES){
    size_t n[LANES],m[LANES];int status[LANES],workers[LANES]={0};
#ifdef HAVE_OPENMP
    #pragma omp parallel for if(threaded) num_threads(LANES)
#endif
    for(unsigned c=0;c<LANES;++c){
      n[c]=FRAMES-used;m[c]=BLOCK;
      status[c]=lsx_pcmdsd_flow(e+c,input[c]+used,out[c],&n[c],&m[c]);
#ifdef HAVE_OPENMP
      workers[c]=omp_get_num_threads();
#endif
    }
    size_t take=n[0],made=m[0];
    for(unsigned c=0;c<LANES;++c){
      C(status[c]==SOX_SUCCESS && n[c]==take && m[c]==made);
      if(threaded)C(workers[c]==LANES);
      C(fwrite(out[c],sizeof(**out),made,f)==made);
    }
    C(take||made);used+=take;produced+=made;
  }
  for(;;){
    size_t made=0;int status=0;
    for(unsigned c=0;c<LANES;++c){
      size_t m=BLOCK;int rc=lsx_pcmdsd_drain(e+c,out[c],&m);
      C(rc==SOX_SUCCESS || rc==SOX_EOF);if(c)C(m==made && status==rc);made=m;status=rc;
      C(fwrite(out[c],sizeof(**out),m,f)==m);
    }
    produced+=made;if(status==SOX_EOF)break;C(made);
  }
  C(produced==FRAMES*64 && !fclose(f));
  for(unsigned c=0;c<LANES;++c)C(lsx_pcmdsd_stop(e+c)==SOX_SUCCESS);
  unsigned passes=1+!!scan;
  printf("scan=%d frames=%zu source_create=%u clone=%u interp_create=%u clone=%u\n",scan,produced,creates[0],clones[0],creates[1],clones[1]);
  C(banks[0]==passes*LANES && banks[1]==passes*LANES);
  return creates[0]!=passes || creates[1]!=passes || clones[0]!=passes*(LANES-1) || clones[1]!=passes*(LANES-1);
}
