/* Allocation-lifetime probe for the actual private rate checkpoint helpers.
 * Synthetic structurally valid FIFO descriptors, no DSP or planner census.
 * Requests are tracked at realloc entry; allocator internals/RSS excluded. */
#include <stdio.h>
#include <stdlib.h>
static void *observed_realloc(void *,size_t);
#define realloc observed_realloc
#include "../../../src/rate.c"
#undef realloc
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static lsx_rate_f64_checkpoint **slot;
static size_t limit, transient, calls, fail_at;
static void *observed_realloc(void *p,size_t n)
{
  if(slot) {
    size_t current=lsx_rate_f64_checkpoint_bytes(*slot);
    if(current>limit || n>limit || current>SIZE_MAX-n) abort();
    if(current+n>transient) transient=current+n;
    if(++calls==fail_at) return NULL;
  }
  return realloc(p,n);
}
static size_t live(const lsx_rate_f64_t *r)
{
  size_t n=0;
  for(int j=0;j<=r->rate.num_stages;++j)n+=r->rate.stages[j].fifo.allocation;
  return n;
}
static void make(lsx_rate_f64_t *r,stage_t *s,unsigned count)
{
  memset(r,0,sizeof(*r));memset(s,0,count*sizeof(*s));
  r->rate.stages=s;r->rate.num_stages=count-1;
  for(unsigned j=0;j<count;++j) {
    fifo_t *f=&s[j].fifo;
    f->allocation=1024+128*j;f->data=malloc(f->allocation);
    if(!f->data)abort();
    f->item_size=8;f->begin=8;f->end=512+64*j;
    memset(f->data,0x37,f->allocation);
  }
}
int main(void)
{
  size_t rows=0, failures=0,max_transient=0;
  for(unsigned count=2;count<=20;++count) {
    for(unsigned fail=0;fail<=count;++fail) {
      lsx_rate_f64_t r;stage_t s[20];
      lsx_rate_f64_checkpoint *a=NULL,*b=NULL;
      make(&r,s,count);
      limit=lsx_rate_f64_checkpoint_required(&r,NULL,NULL);
      slot=&a;calls=transient=fail_at=0;
      C(lsx_rate_f64_save(&r,&a) && lsx_rate_f64_checkpoint_bytes(a)==limit);
      slot=NULL;
      /* Alias has its own metadata but no copied FIFO allocation. */
      for(unsigned j=0;j<count;++j)s[j].fifo.begin+=8;
      size_t alias=lsx_rate_f64_checkpoint_required(&r,NULL,a);
      C(lsx_rate_f64_save_after(&r,&b,a) && b->anchor==a);
      C(lsx_rate_f64_checkpoint_bytes(b)==alias && alias<limit);
      /* Growth in the live FIFO makes the prior alias ineligible. */
      ++r.fifo_epoch;
      for(unsigned j=0;j<count;++j)s[j].fifo.end=s[j].fifo.allocation;
      size_t old=lsx_rate_f64_checkpoint_bytes(a);
      limit=lsx_rate_f64_checkpoint_required(&r,a,NULL);
      C(limit>old);
      slot=&a;calls=transient=0;fail_at=fail;
      int ok=lsx_rate_f64_save(&r,&a);
      slot=NULL;
      if(ok!=(fail==0))fprintf(stderr,"count=%u fail=%u calls=%zu ok=%d\n",count,fail,calls,ok);
      C(ok==(fail==0) && lsx_rate_f64_checkpoint_bytes(a)<=limit);
      C(transient<=2*limit && !lsx_rate_f64_restore_ready(&r,b));
      if(transient>max_transient)max_transient=transient;
      if(ok) {
        C(lsx_rate_f64_checkpoint_bytes(a)==limit);
        size_t combined=live(&r)+limit+alias;
        C(lsx_rate_f64_restore_ready(&r,a));
        lsx_rate_f64_restore(&r,a);
        C(live(&r)+lsx_rate_f64_checkpoint_bytes(a)+lsx_rate_f64_checkpoint_bytes(b)==combined);
        C(!lsx_rate_f64_restore_ready(&r,a));
      } else {C(!a->valid);++failures;}
      lsx_rate_f64_checkpoint_destroy(b);
      lsx_rate_f64_checkpoint_destroy(a);
      for(unsigned j=0;j<count;++j)free(s[j].fifo.data);
      ++rows;
    }
    /* An unmodified epoch can restore via a borrowed anchor. Verify combined
     * ownership conservation when the alias itself owns no FIFO allocation. */
    lsx_rate_f64_t r;stage_t s[20];lsx_rate_f64_checkpoint *a=NULL,*b=NULL;
    make(&r,s,count);
    C(lsx_rate_f64_save(&r,&a));
    for(unsigned j=0;j<count;++j)s[j].fifo.begin+=8;
    C(lsx_rate_f64_save_after(&r,&b,a) && b->anchor==a);
    size_t sum=live(&r)+lsx_rate_f64_checkpoint_bytes(a)+lsx_rate_f64_checkpoint_bytes(b);
    lsx_rate_f64_restore(&r,b);
    C(sum==live(&r)+lsx_rate_f64_checkpoint_bytes(a)+lsx_rate_f64_checkpoint_bytes(b));
    for(unsigned j=0;j<count;++j)C(s[j].fifo.begin==16 && s[j].fifo.data[16]==0x37);
    C(!lsx_rate_f64_restore_ready(&r,a) && !lsx_rate_f64_restore_ready(&r,b));
    lsx_rate_f64_checkpoint_destroy(b);lsx_rate_f64_checkpoint_destroy(a);
    for(unsigned j=0;j<count;++j)free(s[j].fifo.data);
  }
  printf("PASS %zu growth rows, %zu actual realloc refusal paths, 19 alias restores, max observed realloc-entry requested overlap %zu\n",rows,failures,max_transient);
  printf("LP64 context=%zu stage=%zu checkpoint=%zu\n",sizeof(lsx_rate_f64_t),sizeof(stage_t),sizeof(lsx_rate_f64_checkpoint));
  return 0;
}
