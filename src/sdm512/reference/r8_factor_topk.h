/* R8: exact vector top-k over the two bit planes, no per-child struct
 * copying and no scalar insertion sorting. The reduction ignores inactive
 * children; finite rank ties use the original unsigned 128-bit path key.
 * Physical recurrence and squared-cost arithmetic are identical to R7.
 * Requires AVX512F/DQ/VL/VPOPCNTDQ. Other declared policy layouts use
 * the existing factor planner, selected before any search. */
static inline unsigned topk_min(soa_vec a,soa_vec b,unsigned m0,unsigned m1,soa_ivec hi,soa_ivec lo, unsigned depth){
 const soa_vec inf=vdset(INFINITY);
 a=VMASKMOV(inf,(__mmask8)m0,a); b=VMASKMOV(inf,(__mmask8)m1,b);
 double r=_mm512_reduce_min_pd(_mm512_min_pd(a,b));
 unsigned x=(unsigned)VCMP(a,vdset(r),_CMP_EQ_OQ)&m0;
 unsigned y=(unsigned)VCMP(b,vdset(r),_CMP_EQ_OQ)&m1;
 if(!x&&!y)die("topk empty");
 if(__builtin_popcount(x)+__builtin_popcount(y)==1)return x?(unsigned)__builtin_ctz(x):8u+(unsigned)__builtin_ctz(y);
 /* A new 1 at this depth dominates all older bits of the key. */
 unsigned mask=x?x:y;unsigned side=x?0:8;
 if(depth>=64){uint64_t h=_mm512_mask_reduce_min_epu64((__mmask8)mask,hi);mask&=(unsigned)_mm512_cmpeq_epi64_mask(hi,_mm512_set1_epi64((long long)h));}
 uint64_t l=_mm512_mask_reduce_min_epu64((__mmask8)mask,lo);mask&=(unsigned)_mm512_cmpeq_epi64_mask(lo,_mm512_set1_epi64((long long)l));
 return side+(unsigned)__builtin_ctz(mask);
}
#ifdef BEAM_FACTOR_NETWORK
/* Sort the ranks with a fixed bitonic network. Index handling for equal
 * ranks is deliberately immaterial: any tie touching the selected prefix
 * triggers the exact lexicographic selector below. */
static inline void net_stage(soa_vec *r,soa_ivec *ix,soa_ivec perm,unsigned minmask){
 soa_vec other=VPERM(perm,*r);soa_ivec oi=_mm512_permutexvar_epi64(perm,*ix);
 unsigned less=(unsigned)VCMP(other,*r,_CMP_LT_OQ);
 __mmask8 take=(__mmask8)((less&minmask)|(~less&~minmask));
 *r=VMASKMOV(*r,take,other);*ix=_mm512_mask_mov_epi64(*ix,take,oi);
}
static inline void net_sort8(soa_vec *r,soa_ivec *ix,unsigned reverse){
 const soa_ivec j1=_mm512_setr_epi64(1,0,3,2,5,4,7,6),j2=_mm512_setr_epi64(2,3,0,1,6,7,4,5),j4=_mm512_setr_epi64(4,5,6,7,0,1,2,3);
 net_stage(r,ix,j1,0x99u^reverse);net_stage(r,ix,j2,0xc3u^reverse);net_stage(r,ix,j1,0xa5u^reverse);
 net_stage(r,ix,j4,0x0fu^reverse);net_stage(r,ix,j2,0x33u^reverse);net_stage(r,ix,j1,0x55u^reverse);
}
static inline unsigned net_select(soa_vec a,soa_vec b,unsigned m0,unsigned m1,unsigned width,uint64_t indices[8]){
 const soa_vec inf=vdset(INFINITY);a=VMASKMOV(inf,(__mmask8)m0,a);b=VMASKMOV(inf,(__mmask8)m1,b);
 soa_ivec i0=_mm512_setr_epi64(0,1,2,3,4,5,6,7),i1=_mm512_setr_epi64(8,9,10,11,12,13,14,15);
 net_sort8(&a,&i0,0);net_sort8(&b,&i1,255);
 __mmask8 take=VCMP(b,a,_CMP_LT_OQ);a=VMASKMOV(a,take,b);i0=_mm512_mask_mov_epi64(i0,take,i1);
 net_stage(&a,&i0,_mm512_setr_epi64(4,5,6,7,0,1,2,3),0x0f);
 net_stage(&a,&i0,_mm512_setr_epi64(2,3,0,1,6,7,4,5),0x33);
 net_stage(&a,&i0,_mm512_setr_epi64(1,0,3,2,5,4,7,6),0x55);
 unsigned n=(unsigned)(__builtin_popcount(m0)+__builtin_popcount(m1));if(n>width)n=width;
 /* There is always a spare slot (width <= 7). The merge retains the
  * eight globally smallest values, including the first unselected rank. */
 soa_vec nxt=VPERM(_mm512_setr_epi64(1,2,3,4,5,6,7,7),a);
 if(((unsigned)VCMP(a,nxt,_CMP_EQ_OQ))&((1u<<n)-1))return 0;
 _mm512_storeu_si512(indices,i0);return n;
}
#endif
#ifdef BEAM_FACTOR_PARTITION
/* Only the selected SET matters to the next depth: every child recurrence
 * depends on its own parent and position, and tie-breaking uses the complete
 * bit key, never parent order. Partition without globally sorting. Resolve
 * any tie crossing the selection boundary using the original exact key. */
static inline unsigned partition_select(soa_vec a,soa_vec b,unsigned m0,unsigned m1,unsigned width,soa_ivec hi,soa_ivec lo,unsigned depth,uint64_t indices[8]){
 double ranks[16];VSTORE(ranks,a);VSTORE(ranks+8,b);
 unsigned avail=m0|(m1<<8),selected=0,need=width;
 while(avail&&need){
  unsigned count=(unsigned)__builtin_popcount(avail);
  if(count<=need){selected|=avail;break;}
  unsigned first=(unsigned)__builtin_ctz(avail),last=31u-(unsigned)__builtin_clz(avail),mid=(unsigned)__builtin_ctz(_pdep_u32(1u<<(count/2),avail));
  double x=ranks[first],y=ranks[mid],z=ranks[last];double pivot=x<y?(y<z?y:x<z?z:x):(x<z?x:y<z?z:y);
  soa_vec p=vdset(pivot);unsigned lower=((unsigned)VCMP(a,p,_CMP_LT_OQ)|((unsigned)VCMP(b,p,_CMP_LT_OQ)<<8))&avail;
  unsigned eq=((unsigned)VCMP(a,p,_CMP_EQ_OQ)|((unsigned)VCMP(b,p,_CMP_EQ_OQ)<<8))&avail;
  unsigned nl=(unsigned)__builtin_popcount(lower),ne=(unsigned)__builtin_popcount(eq);
  if(nl>=need){avail=lower;continue;}
  selected|=lower;need-=nl;
  if(ne>=need){while(need){unsigned j=topk_min(a,b,eq&255u,eq>>8,hi,lo,depth);selected|=1u<<j;eq&=~(1u<<j);need--;}break;}
  selected|=eq;need-=ne;avail&=~(lower|eq);
 }
 unsigned n0=(unsigned)__builtin_popcount(selected&255u),n1=(unsigned)__builtin_popcount(selected>>8);
 _mm512_mask_compressstoreu_epi64(indices,(__mmask8)selected,_mm512_setr_epi64(0,1,2,3,4,5,6,7));
 _mm512_mask_compressstoreu_epi64(indices+n0,(__mmask8)(selected>>8),_mm512_setr_epi64(8,9,10,11,12,13,14,15));return n0+n1;
}
#endif
#ifdef BEAM_FACTOR_FLOATNET
/* Binary32 proxy is monotonic under the required FE_TONEAREST mode. A
 * collision touching the selected prefix uses the exact binary64/key
 * selector. Physical states, moments and ranks remain binary64. */
static inline void float_stage(__m512 *r,__m512i *ix,__m512i perm,unsigned minmask){
 __m512 other=_mm512_permutexvar_ps(perm,*r);__m512i oi=_mm512_permutexvar_epi32(perm,*ix);
 unsigned less=(unsigned)_mm512_cmp_ps_mask(other,*r,_CMP_LT_OQ);
 __mmask16 take=(__mmask16)((less&minmask)|(~less&~minmask));
 *r=_mm512_mask_mov_ps(*r,take,other);*ix=_mm512_mask_mov_epi32(*ix,take,oi);
}
static inline unsigned floatnet_select(soa_vec a,soa_vec b,unsigned m0,unsigned m1,unsigned width,uint64_t indices[8]){
 const soa_vec inf=vdset(INFINITY);a=VMASKMOV(inf,(__mmask8)m0,a);b=VMASKMOV(inf,(__mmask8)m1,b);
 __m512 r=_mm512_insertf32x8(_mm512_castps256_ps512(_mm512_cvtpd_ps(a)),_mm512_cvtpd_ps(b),1);
 __m512i ix=_mm512_setr_epi32(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15);
 const __m512i j1=_mm512_setr_epi32(1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14),j2=_mm512_setr_epi32(2,3,0,1,6,7,4,5,10,11,8,9,14,15,12,13),j4=_mm512_setr_epi32(4,5,6,7,0,1,2,3,12,13,14,15,8,9,10,11),j8=_mm512_setr_epi32(8,9,10,11,12,13,14,15,0,1,2,3,4,5,6,7);
 float_stage(&r,&ix,j1,0x9999);float_stage(&r,&ix,j2,0xc3c3);float_stage(&r,&ix,j1,0xa5a5);
 float_stage(&r,&ix,j4,0xf00f);float_stage(&r,&ix,j2,0xcc33);float_stage(&r,&ix,j1,0xaa55);
 float_stage(&r,&ix,j8,0x00ff);float_stage(&r,&ix,j4,0x0f0f);float_stage(&r,&ix,j2,0x3333);float_stage(&r,&ix,j1,0x5555);
 unsigned n=(unsigned)(__builtin_popcount(m0)+__builtin_popcount(m1));if(n>width)n=width;
 __m512 next=_mm512_permutexvar_ps(_mm512_setr_epi32(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,15),r);
 if(((unsigned)_mm512_cmp_ps_mask(r,next,_CMP_EQ_OQ))&((1u<<n)-1))return 0;
 _mm512_storeu_si512(indices,_mm512_cvtepu32_epi64(_mm512_castsi512_si256(ix)));return n;
}
#endif
#ifdef BEAM_FACTOR_EXCHANGE
/* Start with each parent's lower-cost legal child. Exchange only the
 * worst selected / best unselected pair until the exact top-W set is
 * obtained. Selection order is irrelevant to independent child arithmetic;
 * rank ties at the partition boundary use the canonical exact selector. */
static inline unsigned extreme(soa_vec a,soa_vec b,unsigned mask,int largest,double *rank){
 const soa_vec fill=vdset(largest?-INFINITY:INFINITY);unsigned m0=mask&255u,m1=mask>>8;
 a=VMASKMOV(fill,(__mmask8)m0,a);b=VMASKMOV(fill,(__mmask8)m1,b);
 *rank=largest?_mm512_reduce_max_pd(_mm512_max_pd(a,b)):_mm512_reduce_min_pd(_mm512_min_pd(a,b));
 unsigned x=(unsigned)VCMP(a,vdset(*rank),_CMP_EQ_OQ)&m0,y=(unsigned)VCMP(b,vdset(*rank),_CMP_EQ_OQ)&m1;
 return x?(unsigned)__builtin_ctz(x):8u+(unsigned)__builtin_ctz(y);
}
static inline unsigned exchange_select(soa_vec a,soa_vec b,unsigned m0,unsigned m1,unsigned width,uint64_t indices[8]){
 unsigned valid=m0|(m1<<8),n=(unsigned)__builtin_popcount(valid);if(n>width)n=width;
 unsigned take1=m1&(~m0|(unsigned)VCMP(b,a,_CMP_LT_OQ));unsigned selected=(m0&~take1)|(take1<<8);unsigned count=(unsigned)__builtin_popcount(selected);
 double dummy;
 while(count<n){selected|=1u<<extreme(a,b,valid&~selected,0,&dummy);count++;}
 while(count>n){selected&=~(1u<<extreme(a,b,selected,1,&dummy));count--;}
 while(valid&~selected){double low,high;unsigned i=extreme(a,b,valid&~selected,0,&low),j=extreme(a,b,selected,1,&high);
  if(low==high)return 0;
  if(low>high)break;
  selected=(selected|(1u<<i))&~(1u<<j);
 }
 unsigned n0=(unsigned)__builtin_popcount(selected&255u);
 _mm512_mask_compressstoreu_epi64(indices,(__mmask8)selected,_mm512_setr_epi64(0,1,2,3,4,5,6,7));
 _mm512_mask_compressstoreu_epi64(indices+n0,(__mmask8)(selected>>8),_mm512_setr_epi64(8,9,10,11,12,13,14,15));return n;
}
#endif
#ifndef BEAM_FACTOR_SELECTOR_ONLY
static int factor_plan_topk(const beam_cfg *c,const beam_state *s,const double *x,uint64_t pos,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
#ifdef BEAM_FACTOR_BLOCKNET
 if(!((c->block_stride==1&&c->width<=7)||(c->block_stride==2&&c->width<=3)))return factor_plan_soa(c,s,x,pos,result,nodes,failed_depth);
 unsigned active=1;
#else
 if(c->block_stride!=1||c->width>7)return factor_plan_soa(c,s,x,pos,result,nodes,failed_depth);
#endif
 soa_front f={0};for(unsigned j=0;j<8;j++)f.s[j]=vdset(s->s.s[j]);
 soa_ivec lo=_mm512_setzero_si512(),hi=lo,hist=_mm512_set1_epi64(s->hist);unsigned n=1,pinidx=0;int pinned=s->retain_n!=0;
 const soa_ivec one=_mm512_set1_epi64(1),hm=_mm512_set1_epi64(PMASK);
 for(unsigned depth=0;depth<c->h;depth++){
  const double *k=c->factor_k[depth];soa_vec v=vdset(x[depth]),t=vdset(0.);
  for(unsigned j=0;j<8;j++){soa_vec z=vdset(c->c.a[j])*f.s[j];v=v+z;t=t+vdset(k[j])*z;}
#ifndef BEAM_FACTOR_PURE
  t=t+vdset(k[8])*f.se;t=t+vdset(k[9])*f.te;t=t+vdset(k[10])*f.ce;t=t+vdset(k[11])*f.ct;
#endif
  soa_vec base=(f.s[0]-vdset(c->c.g[0])*f.s[1])+vdset(x[depth]),common[8];
#ifdef BEAM_FACTOR_BLOCKNET
  unsigned valid=active&abs_le(v,c->c.v_cap);
#else
  unsigned valid=((1u<<n)-1)&abs_le(v,c->c.v_cap);
#endif
  for(unsigned j=1;j<8;j++){common[j]=f.s[j]+f.s[j-1];if(!(j&1))common[j]=common[j]-vdset(c->c.g[j/2])*f.s[j+1];valid&=abs_le(common[j],c->c.cap[j]);}
  soa_ivec h0=_mm512_and_si512(_mm512_slli_epi64(hist,1),hm),h1=_mm512_or_si512(h0,one);
  soa_vec d[2],cost[2];unsigned ok[2];
#ifndef BEAM_FACTOR_PURE
  soa_vec se[2],te[2],ce[2],ct[2];
#endif
  for(unsigned bit=0;bit<2;bit++){
   double y=bit?1.:-1.;d[bit]=base-vdset(y);soa_vec e=vdset(y)-v,q=e+t;
   cost[bit]=f.cost+(vdset(c->factor_d[depth])*q)*q;
#ifndef BEAM_FACTOR_PURE
   se[bit]=f.se+e;te[bit]=f.te+e*vdset((double)(2*depth+1)-c->h);ce[bit]=f.ce;ct[bit]=f.ct;
   if(depth<c->commit){ce[bit]=f.ce+e;ct[bit]=f.ct+e*vdset((double)(2*depth+1)-c->commit);}
   ok[bit]=valid&abs_le(d[bit],c->c.cap[0])&abs_le(cost[bit],DBL_MAX)&abs_le(se[bit],DBL_MAX)&abs_le(te[bit],DBL_MAX)&abs_le(ce[bit],DBL_MAX)&abs_le(ct[bit],DBL_MAX);
#else
   ok[bit]=valid&abs_le(d[bit],c->c.cap[0])&abs_le(cost[bit],DBL_MAX);
#endif
   if(pos+depth>=27){soa_ivec pc=_mm512_popcnt_epi64(bit?h1:h0);ok[bit]&=_mm512_cmpge_epu64_mask(pc,_mm512_set1_epi64(4))&_mm512_cmple_epu64_mask(pc,_mm512_set1_epi64(24));}
  }
  *nodes+=2*n;
  if(!(ok[0]|ok[1])){*failed_depth=depth;return 0;}
  uint64_t indices[8]={0};unsigned nb=0,chosen0=0,chosen1=0;
  unsigned m0=ok[0],m1=ok[1];
#ifdef BEAM_FACTOR_BLOCKNET
  const int boundary=block_boundary(c,s,depth);
  if(!boundary){
   if(active&~15u)die("blocknet interior layout");
   for(unsigned j=0;j<4;j++){indices[j]=j;indices[j+4]=j+8;}
   active=(m0&15u)|((m1&15u)<<4);nb=(unsigned)__builtin_popcount(active);
   if(pinned&&depth<s->retain_n){unsigned bit=getbit(s->retained,depth);if(ok[bit]&(1u<<pinidx))pinidx+=4*bit;else pinned=0;}
  }else {
#endif
#ifdef BEAM_FACTOR_EXCHANGE
  if(depth+1==c->h){indices[0]=topk_min(cost[0],cost[1],m0,m1,hi,lo,depth);nb=1;}
  else nb=exchange_select(cost[0],cost[1],m0,m1,c->width,indices);
  if(!nb)
#endif
#ifdef BEAM_FACTOR_PARTITION
  if(depth+1==c->h){indices[0]=topk_min(cost[0],cost[1],m0,m1,hi,lo,depth);nb=1;}
  else nb=partition_select(cost[0],cost[1],m0,m1,c->width,hi,lo,depth,indices);
  if(!nb)
#endif
#ifdef BEAM_FACTOR_FLOATNET
  nb=floatnet_select(cost[0],cost[1],m0,m1,c->width,indices);
  if(!nb)
#endif
#ifdef BEAM_FACTOR_NETWORK
  nb=net_select(cost[0],cost[1],m0,m1,c->width,indices);
  if(!nb)
#endif
  while(nb<c->width&&(m0|m1)){unsigned z=topk_min(cost[0],cost[1],m0,m1,hi,lo,depth);indices[nb++]=z;if(z<8){m0&=~(1u<<z);chosen0|=1u<<z;}else{m1&=~(1u<<(z-8));chosen1|=1u<<(z-8);}}
  if(pinned&&depth<s->retain_n){unsigned bit=getbit(s->retained,depth),mask=1u<<pinidx,z=pinidx+8*bit;if(ok[bit]&mask){unsigned j=0;while(j<nb&&indices[j]!=z)j++;pinidx=j;if(j==nb)indices[nb++]=z;}else pinned=0;}
#ifdef BEAM_FACTOR_BLOCKNET
  active=(1u<<nb)-1;}
#endif
  (void)chosen0;(void)chosen1;
  soa_ivec idx=VLOADI((const soa_ivec*)indices);
  soa_ivec add=_mm512_set1_epi64((long long)(UINT64_C(1)<<(depth%64)));
  soa_ivec lo1=depth<64?_mm512_or_si512(lo,add):lo,hi1=depth>=64?_mm512_or_si512(hi,add):hi;
  if(depth+1==c->h){unsigned z=(unsigned)indices[0],lane=z&7;uint64_t l[8],h[8];_mm512_storeu_si512(l,z<8?lo:lo1);_mm512_storeu_si512(h,z<8?hi:hi1);result[0]=l[lane];result[1]=h[lane];return 1;}
  lo=_mm512_permutex2var_epi64(lo,idx,lo1);hi=_mm512_permutex2var_epi64(hi,idx,hi1);hist=_mm512_permutex2var_epi64(h0,idx,h1);
  f.s[0]=soa_pick(d[0],d[1],idx);for(unsigned j=1;j<8;j++)f.s[j]=VPERM(idx,common[j]);
  f.cost=soa_pick(cost[0],cost[1],idx);
#ifndef BEAM_FACTOR_PURE
  f.se=soa_pick(se[0],se[1],idx);f.te=soa_pick(te[0],te[1],idx);f.ce=soa_pick(ce[0],ce[1],idx);f.ct=soa_pick(ct[0],ct[1],idx);
#endif
  n=nb;
 }
 return 0;
}
#undef plan
#define plan factor_plan_topk

#endif /* BEAM_FACTOR_SELECTOR_ONLY */
