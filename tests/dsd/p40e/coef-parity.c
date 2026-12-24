#include "rate.c"
#include <inttypes.h>
#define C(x) do{if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);return 3;}}while(0)
static size_t poly_words(const lsx_rate_f64_t*c)
{
 for(int j=0;j<c->rate.num_stages;j++){
  const stage_t*s=&c->rate.stages[j];
  for(size_t f=0;f<array_length(poly_firs);f++)for(size_t o=0;o<array_length(poly_firs[f].interp);o++)
   if(s->fn&&s->fn==poly_firs[f].interp[o].fn)
    return (size_t)s->n*(o?((size_t)1<<s->phase_bits):(size_t)s->L)*(o+1);
 }
 return 0;
}
static uint64_t delta(const lsx_rate_f64_t*a,const lsx_rate_f64_t*b,uint64_t*n)
{
 uint64_t d=0;
 for(unsigned k=0;k<2;k++){
  const dft_filter_t*x=&a->shared.dft_filter[k],*y=&b->shared.dft_filter[k];
  if(x->dft_length!=y->dft_length||x->num_taps!=y->num_taps||x->post_peak!=y->post_peak)return UINT64_MAX;
  for(size_t i=0;i<x->dft_length;i++)d+=memcmp(x->coefs+i,y->coefs+i,sizeof(double))!=0;
  *n+=x->dft_length;
 }
 size_t m=poly_words(a);
 if(m!=poly_words(b))return UINT64_MAX;
 for(size_t i=0;i<m;i++)d+=memcmp(a->shared.poly_fir_coefs+i,b->shared.poly_fir_coefs+i,sizeof(double))!=0;
 *n+=m;return d;
}
int main(void)
{
 const uint32_t rates[]={1,3,17,127,257,1000,7350,44100,44101,48000,48001,192000,705600,UINT32_MAX};
 const uint32_t work[]={88200,176400,352800,352800,705600,176400,176400};
 const uint32_t native[]={2822400,5644800,11289600,22579200,45158400,22579200,45158400};
 for(size_t k=0;k<array_length(work);k++)for(size_t j=0;j<array_length(rates);j++){
  /* For the two alternative native roles, the cold 1 Hz case is large but feasible. */
  C(sox_init()==SOX_SUCCESS);
  lsx_rate_f64_config cfg={rates[j],work[k],180.,95.,50},it={work[k],native[k],180.,95.,50};
  lsx_rate_f64_t *a=NULL,*b=NULL,*c=NULL,*d=NULL;
  C(lsx_rate_f64_create_paced(&cfg,&a)==SOX_DSD_OK);
  C(lsx_rate_f64_create_paced(&it,&b)==SOX_DSD_OK);
  C(lsx_rate_f64_create_paced(&cfg,&c)==SOX_DSD_OK);
  C(lsx_rate_f64_create_paced(&it,&d)==SOX_DSD_OK);
  uint64_t n=0,ds=delta(a,c,&n),di=delta(b,d,&n);
  printf("%u\t%u\t%u\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\n",rates[j],work[k],native[k],n,ds,di);fflush(stdout);
  lsx_rate_f64_destroy(d);lsx_rate_f64_destroy(c);lsx_rate_f64_destroy(b);lsx_rate_f64_destroy(a);
  C(sox_quit()==SOX_SUCCESS);
 }
 return 0;
}
