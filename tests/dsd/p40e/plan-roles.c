#include "rate.c"
#include <inttypes.h>
#define C(x) do{if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);return 3;}}while(0)
int main(int argc,char **argv){
 C(sox_init()==SOX_SUCCESS);
 C(argc==2);
 unsigned m=(unsigned)strtoul(argv[1],NULL,10);C(m==8||m==10||m==12||m==16);
 sox_globals.log2_dft_min_size=m;
 uint32_t clocks[]={88200,176400,352800,705600};
 uint32_t native[]={2822400,5644800,11289600,22579200,45158400};
 uint32_t working[]={88200,176400,352800,352800,705600};
 uint32_t a[1024],b[1024];size_t ncases=0;
 #define ADD(A,B) do {uint32_t x=(A),y=(B);int seen=0; for(size_t z=0;z<ncases;z++)if(a[z]==x&&b[z]==y)seen=1; if(!seen){C(ncases<array_length(a));a[ncases]=x;b[ncases++]=y;}}while(0)
 for(size_t t=0;t<array_length(clocks);t++){
  uint32_t clock=clocks[t];
  for(unsigned k=2;k<=7;k++)for(int delta=-2;delta<=2;delta++){ADD(clock/((uint32_t)1<<k)+delta,clock);ADD(clock*((uint32_t)1<<k)+delta,clock);}
  const uint32_t lows[]={1,2,3,5,9,13,17,23,37,97,257,997,4093,8191,65521,44101,48001,UINT32_MAX-2};
  for(size_t z=0;z<array_length(lows);z++)ADD(lows[z],clock);
  uint32_t rand=UINT32_C(0x42d23f8b);
  for(unsigned k=0;k<64;k++){rand=1664525u*rand+1013904223u;ADD((rand>>((k%4)*8))|1u,clock);}
 }
 for(size_t z=0;z<array_length(native);z++)ADD(working[z],native[z]);
 ADD(176400,22579200);ADD(176400,45158400);
 for(size_t k=0;k<ncases;k++){
  lsx_rate_f64_config cfg={a[k],b[k],180.,95.,50};lsx_rate_f64_t*c=NULL;
  C(lsx_rate_f64_create_paced(&cfg,&c)==SOX_DSD_OK);
  printf("ctx\t%u\t%u\t%d\t%"PRIu64"\n",cfg.input_hz,cfg.output_hz,c->rate.num_stages,c->padding_limit);
  for(int i=0;i<c->rate.num_stages;i++){
    stage_t*s=&c->rate.stages[i];int dft=s->fn==dft_stage_fn,half=0,rat=0;
    for(size_t z=0;z<array_length(half_firs);z++)if(s->fn==half_firs[z].fn)half=1;
    for(size_t z=0;z<array_length(poly_firs);z++)if(s->fn==poly_firs[z].interp[0].fn)rat=1;
    dft_filter_t*f=dft?&c->shared.dft_filter[s->dft_filter_num]:NULL;
    printf("stage\t%u\t%u\t%d\t%s\t%d\t%d\t%"PRIu64"\t%"PRIu64"\t%"PRId64"\t%zu\t%zu\t%zu\t%zu\t%d\t%d\n",cfg.input_hz,cfg.output_hz,i,dft?"dft":half?"half":rat?"rational":s->exact_den?"exact":"fixed",s->L,s->step.parts.integer,s->exact_num,s->exact_den,s->step.all,s->preload,s->pre_post,(size_t)(f?f->dft_length:0),(size_t)(f?f->num_taps:0),s->remL,s->remM);
  }
  size_t fixed=sizeof(*c),poly=0,dft_bytes=0;
  if(!c->identity)fixed+=(c->rate.num_stages+1)*sizeof(stage_t)+(c->shared_refs?sizeof(*c->shared_refs):0);
  for(int j=0;j<2;j++) if(c->shared.dft_filter[j].coefs)
    dft_bytes+=(size_t)c->shared.dft_filter[j].dft_length*sizeof(double);
  if(c->shared.poly_fir_coefs) {
    for(int j=0;j<c->rate.num_stages;j++) {
      stage_t *s=&c->rate.stages[j];
      for(size_t f=0;f<array_length(poly_firs);f++)for(size_t o=0;o<array_length(poly_firs[f].interp);o++)
        if(s->fn && s->fn==poly_firs[f].interp[o].fn) {
          C(s->n>0 && s->L>0);if(o!=0)C(s->phase_bits>=0 && s->phase_bits<31);
          size_t phases=o==0?(size_t)s->L:(size_t)1<<s->phase_bits;
          /* Worst permitted coefficient interpolation order is three.
           * Use four coefficients even when actual order is lower. */
          size_t upper=(size_t)s->n*phases*4*sizeof(double);
          if(upper>poly)poly=upper;
        }
    }
    C(poly>0);
  }
  fprintf(stderr,"fixed\t%u\t%u\t%zu\t%zu\t%zu\n",cfg.input_hz,cfg.output_hz,fixed,poly,dft_bytes);
  fflush(stdout);
  lsx_rate_f64_destroy(c);
 }
 C(sox_quit()==SOX_SUCCESS);return 0;
}

