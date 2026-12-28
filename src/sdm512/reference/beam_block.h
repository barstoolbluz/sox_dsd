/* R6 experimental block-pruned frontier. Every native decision is checked
 * against the original bounds, but all legal children within a short block
 * survive until its declared rank boundary. No retry, recovery, widening on
 * exhaustion or physical-order change. Retained suffix is a normal lane. */
#define BLOCK_PATH_MAX (9u*8u)
static inline int block_boundary(const beam_cfg *c,const beam_state *s,unsigned depth){
 unsigned k=depth+1;return k%c->block_stride==0||k==c->h||k==c->commit||k==s->retain_n;
}
/* Common native cost and projection moments; omit terminal rank only at
 * an unranked interior depth. Finite accumulated quantities remain required. */
static inline int block_accumulate(const beam_cfg *c,const path *p,path *r,double e,unsigned depth,unsigned bit){
 double dc=r->s.s[0];r->cost=p->cost+e*e+c->dcpen*dc*dc;
 r->se=p->se+e;r->te=p->te+e*((double)(2*depth+1)-c->h);r->ce=p->ce;r->ct=p->ct;
 if(depth<c->commit){r->ce=p->ce+e;r->ct=p->ct+e*((double)(2*depth+1)-c->commit);}
 if(!isfinite(r->cost)||!isfinite(r->se)||!isfinite(r->te)||!isfinite(r->ce)||!isfinite(r->ct))return 0;
 setbit(r->bits,depth,bit);return 1;
}
#ifndef BEAM_BLOCK_FAST
static inline int block_child(const beam_cfg *c,const path *p,double x,uint64_t pos,unsigned depth,unsigned bit,path *r){
 double v=qvalue(&c->c,&p->s,x);if(!(fabs(v)<=c->c.v_cap))return 0;
 int y=bit?1:-1;*r=*p;r->s=advance(&c->c,&p->s,x,y);if(!legal(&c->c,&r->s))return 0;
 r->hist=((p->hist<<1)|bit)&PMASK;unsigned pc=pop(r->hist);if(pos+depth>=27&&(pc<4||pc>24))return 0;
 return block_accumulate(c,p,r,(double)y-v,depth,bit);
}
#endif
#ifdef BEAM_BLOCK_FAST
static inline unsigned block_pair(const beam_cfg *c,const path *p,double x,uint64_t pos,unsigned depth,path r[2]){
 double v=qvalue(&c->c,&p->s,x);if(!(fabs(v)<=c->c.v_cap))return 0;
 const double *z=p->s.s,*g=c->c.g;state q;
 double base=(z[0]-g[0]*z[1])+x;q.s[0]=0.;
 q.s[1]=z[1]+z[0];q.s[2]=(z[2]+z[1])-g[1]*z[3];q.s[3]=z[3]+z[2];q.s[4]=(z[4]+z[3])-g[2]*z[5];q.s[5]=z[5]+z[4];q.s[6]=(z[6]+z[5])-g[3]*z[7];q.s[7]=z[7]+z[6];
 for(unsigned j=1;j<8;j++)if(!(fabs(q.s[j])<=c->c.cap[j]))return 0;
 unsigned mask=0;for(unsigned bit=0;bit<2;bit++){
  int y=bit?1:-1;double d=base-(double)y;if(!(fabs(d)<=c->c.cap[0]))continue;
  uint32_t hist=((p->hist<<1)|bit)&PMASK;unsigned pc=pop(hist);if(pos+depth>=27&&(pc<4||pc>24))continue;
  path *t=r+bit;*t=*p;t->s=q;t->s.s[0]=d;t->hist=hist;
  if(block_accumulate(c,p,t,(double)y-v,depth,bit))mask|=1u<<bit;
 }return mask;
}
#endif
static int block_plan(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 path pool[2][BLOCK_PATH_MAX];unsigned idx[2][BLOCK_PATH_MAX],side=0,n=1,pin_idx=0;int pinned=s->retain_n!=0;
 pool[0][0]=(path){.s=s->s,.hist=s->hist};idx[0][0]=0;
 for(unsigned depth=0;depth<c->h;depth++){
  const int boundary=block_boundary(c,s,depth),track=pinned&&depth<s->retain_n;
  path *a=pool[side],*b=pool[side^1];unsigned *ia=idx[side],*ib=idx[side^1],nb=0,used=0,pin_child=BLOCK_PATH_MAX;
  for(unsigned i=0;i<n;i++){
   path pair[2];const path *p=a+ia[i];unsigned mask=0;*nodes+=2;
#ifdef BEAM_BLOCK_FAST
   mask=boundary?child_pair(c,p,x[depth],position,depth,pair):block_pair(c,p,x[depth],position,depth,pair);
#else
   for(unsigned bit=0;bit<2;bit++)if(boundary?child(c,p,x[depth],position,depth,bit,pair+bit):block_child(c,p,x[depth],position,depth,bit,pair+bit))mask|=1u<<bit;
#endif
   for(unsigned bit=0;bit<2;bit++)if(mask&(1u<<bit)){
    if(used>=BLOCK_PATH_MAX)die("internal block frontier bound");
#ifdef BEAM_VIABILITY
    if(boundary&&r7_check(c,depth)){
     unsigned remaining=c->h-depth-1,steps=c->viability_steps<remaining?c->viability_steps:remaining;
     if(!r7_viable(c,&pair[bit].s,pair[bit].hist,x+depth+1,position+depth+1,steps,nodes))continue;
    }
#endif
    b[used]=pair[bit];
    if(track&&i==pin_idx&&bit==getbit(s->retained,depth))pin_child=used;
    if(boundary)insert_index(b,ib,&nb,c->width,used);else ib[nb++]=used;
    used++;
   }
  }
  if(track){
   if(pin_child==BLOCK_PATH_MAX)pinned=0;
   else {unsigned j=0;while(j<nb&&ib[j]!=pin_child)j++;if(j==nb){if(!boundary||nb>=BLOCK_PATH_MAX)die("internal block pin bound");ib[nb++]=pin_child;}pin_idx=j;}
  }
  if(!nb){*failed_depth=depth;return 0;}
  if(depth+1==c->h){unsigned best=ib[0];for(unsigned j=1;j<nb;j++)if(precedes(b+ib[j],b+best))best=ib[j];result[0]=b[best].bits[0];result[1]=b[best].bits[1];return 1;}
  n=nb;side^=1;
 }
 return 0;
}
#undef plan
#define plan block_plan
