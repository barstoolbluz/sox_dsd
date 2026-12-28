/* Exact lane-wise completed-square rank; only static dispatch to the scalar
 * implementation for widths/cadences that exceed the eight-lane layout. */
static int factor_plan_soa(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 if(!((c->block_stride==1&&c->width<=7)||(c->block_stride==2&&c->width<=3)))return factor_plan(c,s,x,position,result,nodes,failed_depth);
 soa_front f={0};path initial={.s=s->s,.hist=s->hist};soa_put(&f,&initial,0);
 soa_key old[8]={{.hist=s->hist}},keys[8];unsigned n=1,pin_idx=0;int pinned=s->retain_n!=0;
 #if 1
 unsigned active=1;int interior=0;
#endif
 for(unsigned depth=0;depth<c->h;depth++){
  const int boundary=block_boundary(c,s,depth),track=pinned&&depth<s->retain_n;
  unsigned nb=0;soa_vec v=vdset(x[depth]),t=vdset(0.);const double *k=c->factor_k[depth];
  for(unsigned j=0;j<8;j++){soa_vec z=vdset(c->c.a[j])*f.s[j];v=v+z;t=t+vdset(k[j])*z;}
  t=t+vdset(k[8])*f.se;t=t+vdset(k[9])*f.te;t=t+vdset(k[10])*f.ce;t=t+vdset(k[11])*f.ct;
  soa_vec base=(f.s[0]-vdset(c->c.g[0])*f.s[1])+vdset(x[depth]),common[8];
  __mmask8 valid=(__mmask8)active&abs_le(v,c->c.v_cap);
  for(unsigned j=1;j<8;j++){common[j]=f.s[j]+f.s[j-1];if(!(j&1))common[j]=common[j]-vdset(c->c.g[j/2])*f.s[j+1];valid&=abs_le(common[j],c->c.cap[j]);}
  soa_vec d[2],cost[2],se[2],te[2],ce[2],ct[2];double rk[2][8];__mmask8 ok[2];
  for(unsigned bit=0;bit<2;bit++){
   double y=bit?1.:-1.;d[bit]=base-vdset(y);soa_vec e=vdset(y)-v,q=e+t;
   cost[bit]=f.cost+(vdset(c->factor_d[depth])*q)*q;
   se[bit]=f.se+e;te[bit]=f.te+e*vdset((double)(2*depth+1)-c->h);ce[bit]=f.ce;ct[bit]=f.ct;
   if(depth<c->commit){ce[bit]=f.ce+e;ct[bit]=f.ct+e*vdset((double)(2*depth+1)-c->commit);}
   ok[bit]=valid&abs_le(d[bit],c->c.cap[0])&abs_le(cost[bit],DBL_MAX)&abs_le(se[bit],DBL_MAX)&abs_le(te[bit],DBL_MAX)&abs_le(ce[bit],DBL_MAX)&abs_le(ct[bit],DBL_MAX);
   if(boundary)VSTORE(rk[bit],cost[bit]);
  }
  *nodes+=2*n;unsigned pinbit=track?getbit(s->retained,depth):0;soa_key pkey={0};int pvalid=0;
#if 1
  unsigned interior_active=0;
  /* An interior stage has <=4 compact parents. Lay out the two children
   * in fixed four-lane bit planes, with holes masked rather than compacted.
   * Visit plane lanes in the original parent-major order at the boundary. */
  for(unsigned ord=0;ord<8;ord++){
   unsigned l=interior?((ord>>1)+4*(ord&1)):ord;
   for(unsigned bit=0;bit<2;bit++)if(ok[bit]&(1u<<l)){
#else
  for(unsigned l=0;l<n;l++)for(unsigned bit=0;bit<2;bit++)if(ok[bit]&(1u<<l)){
#endif
   soa_key k=old[l];k.hist=((k.hist<<1)|bit)&PMASK;unsigned pc=pop(k.hist);if(position+depth>=27&&(pc<4||pc>24))continue;

   if(boundary)k.rank=rk[bit][l];
   k.src=l+8*bit;setbit(k.bits,depth,bit);
   if(track&&l==pin_idx&&bit==pinbit){pkey=k;pvalid=1;}
   if(boundary)soa_insert(keys,&nb,c->width,k);
#if 1
   else {if(l>=4)die("internal bit-plane parent bound");unsigned slot=l+4*bit;keys[slot]=k;interior_active|=1u<<slot;nb++;}
  }}
  if(!boundary){
   if(!nb){*failed_depth=depth;return 0;}
   if(track){if(pvalid)pin_idx=pin_idx+4*pinbit;else pinned=0;}
   /* Fixed lane mapping, preserving every selected binary64 lane value. */
   const soa_ivec idx=_mm512_setr_epi64(0,1,2,3,8,9,10,11);
   f.s[0]=soa_pick(d[0],d[1],idx);for(unsigned j=1;j<8;j++)f.s[j]=VPERM(idx,common[j]);
   f.cost=soa_pick(cost[0],cost[1],idx);f.se=soa_pick(se[0],se[1],idx);f.te=soa_pick(te[0],te[1],idx);f.ce=soa_pick(ce[0],ce[1],idx);f.ct=soa_pick(ct[0],ct[1],idx);
   for(unsigned j=0;j<8;j++)if(interior_active&(1u<<j))old[j]=keys[j];
   active=interior_active;n=nb;interior=1;continue;
  }
#else
   else {if(nb>=8)die("internal block SIMD frontier bound");keys[nb++]=k;}
  }
#endif
  if(track){if(pvalid){unsigned j=0;while(j<nb&&keys[j].src!=pkey.src)j++;pin_idx=j;if(j==nb){if(!boundary||nb>=8)die("internal block SIMD pin bound");keys[nb++]=pkey;}}else pinned=0;}
  if(!nb){*failed_depth=depth;return 0;}
  if(depth+1==c->h){unsigned best=0;for(unsigned j=1;j<nb;j++)if(soa_before(keys+j,keys+best))best=j;result[0]=keys[best].bits[0];result[1]=keys[best].bits[1];return 1;}
  uint64_t indices[8]={0};for(unsigned j=0;j<nb;j++)indices[j]=keys[j].src;soa_ivec idx=VLOADI((const soa_ivec *)indices);
  f.s[0]=soa_pick(d[0],d[1],idx);for(unsigned j=1;j<8;j++)f.s[j]=VPERM(idx,common[j]);
  f.cost=soa_pick(cost[0],cost[1],idx);f.se=soa_pick(se[0],se[1],idx);f.te=soa_pick(te[0],te[1],idx);f.ce=soa_pick(ce[0],ce[1],idx);f.ct=soa_pick(ct[0],ct[1],idx);
  memcpy(old,keys,nb*sizeof(soa_key));n=nb;
#if 1
  active=(1u<<n)-1;interior=0;
#endif
 }
 return 0;
}
#undef plan
#define plan factor_plan_soa
