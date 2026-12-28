/* Finite-horizon relaxed quadratic objective, completed squares.
 * q=[a_j*s_j, sum(e), sum(f_h*e), commit_sum(e), commit_sum(f_c*e)].
 * The rank is sum_j d_j*(e_j+K_j*q_j)^2. In exact real arithmetic it
 * differs from the original complete-path objective by a constant for
 * a fixed initial state. Binary64 evaluation is a NEW policy. The rank
 * is a continuous relaxation, not a certified binary feasibility bound. */
static inline unsigned factor_pair(const beam_cfg *c,const path *p,double x,uint64_t pos,unsigned depth,path r[2]){
 const double *k=c->factor_k[depth];double v=x,t=0.;
 for(unsigned j=0;j<8;j++){double z=c->c.a[j]*p->s.s[j];v=v+z;t=t+k[j]*z;}
 t=t+k[8]*p->se;t=t+k[9]*p->te;t=t+k[10]*p->ce;t=t+k[11]*p->ct;
 if(!(fabs(v)<=c->c.v_cap))return 0;
 unsigned mask=0;for(unsigned bit=0;bit<2;bit++){
  int y=bit?1:-1;state s=advance(&c->c,&p->s,x,y);if(!legal(&c->c,&s))continue;
  uint32_t hist=((p->hist<<1)|bit)&PMASK;unsigned pc=pop(hist);if(pos+depth>=27&&(pc<4||pc>24))continue;
  double e=(double)y-v,q=e+t;path *z=r+bit;*z=*p;z->s=s;z->hist=hist;z->rank=p->rank+(c->factor_d[depth]*q)*q;
  z->se=p->se+e;z->te=p->te+e*((double)(2*depth+1)-c->h);
  if(depth<c->commit){z->ce=p->ce+e;z->ct=p->ct+e*((double)(2*depth+1)-c->commit);}
  if(!isfinite(z->rank)||!isfinite(z->se)||!isfinite(z->te)||!isfinite(z->ce)||!isfinite(z->ct))continue;
  setbit(z->bits,depth,bit);mask|=1u<<bit;
 }
 return mask;
}
static int factor_plan(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 path pool[2][BLOCK_PATH_MAX];unsigned idx[2][BLOCK_PATH_MAX],side=0,n=1,pin_idx=0;int pinned=s->retain_n!=0;
 pool[0][0]=(path){.s=s->s,.hist=s->hist};idx[0][0]=0;
 for(unsigned depth=0;depth<c->h;depth++){
  const int boundary=block_boundary(c,s,depth),track=pinned&&depth<s->retain_n;
  path *a=pool[side],*b=pool[side^1];unsigned *ia=idx[side],*ib=idx[side^1],nb=0,used=0,pin_child=BLOCK_PATH_MAX;
  for(unsigned i=0;i<n;i++){
   path pair[2];*nodes+=2;unsigned mask=factor_pair(c,a+ia[i],x[depth],position,depth,pair);
   for(unsigned bit=0;bit<2;bit++)if(mask&(1u<<bit)){
    if(used>=BLOCK_PATH_MAX)die("internal factor frontier bound");
    b[used]=pair[bit];if(track&&i==pin_idx&&bit==getbit(s->retained,depth))pin_child=used;
    if(boundary)insert_index(b,ib,&nb,c->width,used);else ib[nb++]=used;
    used++;
   }
  }
  if(track){if(pin_child==BLOCK_PATH_MAX)pinned=0;else{unsigned j=0;while(j<nb&&ib[j]!=pin_child)j++;if(j==nb){if(!boundary||nb>=BLOCK_PATH_MAX)die("internal factor pin bound");ib[nb++]=pin_child;}pin_idx=j;}}
  if(!nb){*failed_depth=depth;return 0;}
  if(depth+1==c->h){unsigned best=ib[0];for(unsigned j=1;j<nb;j++)if(precedes(b+ib[j],b+best))best=ib[j];result[0]=b[best].bits[0];result[1]=b[best].bits[1];return 1;}
  n=nb;side^=1;
 }
 return 0;
}
#undef plan
#define plan factor_plan
