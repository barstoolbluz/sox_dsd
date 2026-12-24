#include "rate.c"
#define C(x) do{if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);exit(3);}++checks;}while(0)
static unsigned checks;
static void pair(lsx_rate_f64_t*a,lsx_rate_f64_t*b)
{
 double x[1025],y[4096],z[4096];
 for(size_t i=0;i<1025;i++)x[i]=((int)(i%31)-15)*.001;
 size_t at=0;uint64_t total=0,expected=0;
 C(lsx_dsd_count_convert(1025,a->input_hz,a->output_hz,&expected));
 while(at<1025){size_t ia=1025-at,ib=ia,na=127,nb=na;
  sox_dsd_status_t sa=lsx_rate_f64_process(a,x+at,&ia,y,&na),sb=lsx_rate_f64_process(b,x+at,&ib,z,&nb);
  C(sa==sb&&ia==ib&&na==nb&&(ia||na)&&!memcmp(y,z,na*sizeof(double)));
  at+=ia;total+=na;
 }
 for(;;){size_t na=4096,nb=na;sox_dsd_status_t sa=lsx_rate_f64_finish(a,expected,y,&na),sb=lsx_rate_f64_finish(b,expected,z,&nb);
  C(sa==sb&&na==nb&&!memcmp(y,z,na*sizeof(double)));total+=na;if(sa==SOX_DSD_DONE)break;C(sa==SOX_DSD_NEED_OUTPUT&&na);
 }
 C(total==expected);
}
int main(void)
{
 C(sox_init()==SOX_SUCCESS);
 const uint32_t pairs[][2]={{44101,88200},{192000,88200},{88200,2822400},{44100,44100},{UINT32_MAX,88200}};
 for(size_t k=0;k<array_length(pairs);k++){
  lsx_rate_f64_config cfg={pairs[k][0],pairs[k][1],180.,95.,50};
  lsx_rate_f64_t *a=NULL,*b=NULL,*c=NULL,*ref=NULL,*rejected=NULL;lsx_rate_f64_checkpoint *anchor=NULL,*snap=NULL;
  C(lsx_rate_f64_create_paced(&cfg,&a)==SOX_DSD_OK);
  C(lsx_rate_f64_save(a,&anchor));
  C(lsx_rate_f64_clone_pristine(a,&b)==SOX_DSD_OK);
  C(lsx_rate_f64_clone_pristine(b,&c)==SOX_DSD_OK);
  C(lsx_rate_f64_create_paced(&cfg,&ref)==SOX_DSD_OK);
  C(a!=b&&a!=c&&b!=c);
  if(!a->identity){
   C(a->shared_refs==b->shared_refs&&b->shared_refs==c->shared_refs&&*a->shared_refs==3);
   C(a->shared.poly_fir_coefs==b->shared.poly_fir_coefs);
   for(int i=0;i<a->rate.num_stages;i++){
    C(a->rate.stages[i].shared==&a->shared&&b->rate.stages[i].shared==&b->shared);
    if(a->rate.stages[i].fifo.data)C(a->rate.stages[i].fifo.data!=b->rate.stages[i].fifo.data);
   }
   for(int j=0;j<2;j++)C(a->shared.dft_filter[j].coefs==c->shared.dft_filter[j].coefs);
  }
  C(lsx_rate_f64_restore_ready(a,anchor));lsx_rate_f64_restore(a,anchor);lsx_rate_f64_checkpoint_destroy(anchor);
  if(!a->identity)C(*b->shared_refs==3);
  lsx_rate_f64_destroy(a);
  if(!b->identity)C(*b->shared_refs==2);
  C(lsx_rate_f64_save(b,&snap));
  {double in[17]={0},out[32];size_t ni=17,no=32;C(lsx_rate_f64_process(b,in,&ni,out,&no)<=SOX_DSD_NEED_OUTPUT);C(lsx_rate_f64_clone_pristine(b,&rejected)==SOX_DSD_BAD_ARGUMENT&&!rejected);}
  C(lsx_rate_f64_restore_ready(b,snap));lsx_rate_f64_restore(b,snap);lsx_rate_f64_checkpoint_destroy(snap);
  lsx_rate_f64_destroy(c);
  if(!b->identity)C(*b->shared_refs==1);
  pair(b,ref);lsx_rate_f64_destroy(ref);lsx_rate_f64_destroy(b);
  printf("PASS %u -> %u donor destroyed before sibling, checkpoint after clone, exact words\n",cfg.input_hz,cfg.output_hz);
 }
 C(sox_quit()==SOX_SUCCESS);printf("PASS %u assertions\n",checks);return 0;
}
