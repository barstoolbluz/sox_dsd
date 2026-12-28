/* Four/eight-lane structure-of-arrays beam frontier. Preserve R2 rank operation
 * order, candidate legality, tie-break, parent order, and pinned suffix.
 * Only the selected paths are permuted into the next frontier. The extra
 * (pinned) parent is handled separately, not dropped. */
#include <immintrin.h>
#ifndef SOA_LANES
#define SOA_LANES 8
#endif
#if SOA_LANES == 2
typedef __m128d soa_vec; typedef __m128i soa_ivec;
#define VSET _mm_set1_pd
#define VMASKMOV _mm_mask_mov_pd
#define VCMP _mm_cmp_pd_mask
#define VANDNOT _mm_andnot_pd
#define VPERM2 _mm_permutex2var_pd
#define VPERM(idx,v) _mm_permutevar_pd((v),_mm_slli_epi64((idx),1))
#define VSTORE _mm_storeu_pd
#define VLOADI _mm_loadu_si128
#elif SOA_LANES == 4
typedef __m256d soa_vec; typedef __m256i soa_ivec;
#define VSET _mm256_set1_pd
#define VMASKMOV _mm256_mask_mov_pd
#define VCMP _mm256_cmp_pd_mask
#define VANDNOT _mm256_andnot_pd
#define VPERM2 _mm256_permutex2var_pd
#define VPERM _mm256_permutexvar_pd
#define VSTORE _mm256_storeu_pd
#define VLOADI _mm256_loadu_si256
#elif SOA_LANES == 8
typedef __m512d soa_vec; typedef __m512i soa_ivec;
#define VSET _mm512_set1_pd
#define VMASKMOV _mm512_mask_mov_pd
#define VCMP _mm512_cmp_pd_mask
#define VANDNOT _mm512_andnot_pd
#define VPERM2 _mm512_permutex2var_pd
#define VPERM _mm512_permutexvar_pd
#define VSTORE _mm512_storeu_pd
#define VLOADI _mm512_loadu_si512
#else
#error unsupported SoA lane count
#endif
typedef struct {soa_vec s[8],cost,se,te,ce,ct;} soa_front;
#include "beam_rankset.h"
static inline soa_vec vdset(double v){return VSET(v);}
static inline __mmask8 abs_le(soa_vec x,double b){return VCMP(VANDNOT(vdset(-0.),x),vdset(b),_CMP_LE_OQ);}
static inline soa_vec soa_pick(soa_vec a,soa_vec b,soa_ivec idx){return VPERM2(a,idx,b);}
static inline void soa_put(soa_front *f,const path *p,unsigned lane){const __mmask8 m=(__mmask8)(1u<<lane);for(unsigned j=0;j<8;j++)f->s[j]=VMASKMOV(f->s[j],m,vdset(p->s.s[j]));f->cost=VMASKMOV(f->cost,m,vdset(p->cost));f->se=VMASKMOV(f->se,m,vdset(p->se));f->te=VMASKMOV(f->te,m,vdset(p->te));f->ce=VMASKMOV(f->ce,m,vdset(p->ce));f->ct=VMASKMOV(f->ct,m,vdset(p->ct));}
#ifdef SOA_REUSE_PIN
/* The retained prefix is already a frontier member (including the optional
 * extra lane). Reuse its evaluated child. Materialize an extra path only
 * when its selected index cannot fit in the SIMD frontier. */
static inline path soa_extract(const soa_front *f,const soa_key *k,unsigned lane){
 path p={.rank=k->rank,.bits={k->bits[0],k->bits[1]},.hist=k->hist};double t[SOA_LANES];
 for(unsigned j=0;j<8;j++){VSTORE(t,f->s[j]);p.s.s[j]=t[lane];}
 VSTORE(t,f->cost);p.cost=t[lane];VSTORE(t,f->se);p.se=t[lane];VSTORE(t,f->te);p.te=t[lane];VSTORE(t,f->ce);p.ce=t[lane];VSTORE(t,f->ct);p.ct=t[lane];return p;
}
#endif
static int plan_soa(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 if(c->width>SOA_LANES)return plan_index(c,s,x,position,result,nodes,failed_depth); /* fixed width dispatch, not failure recovery */
 soa_front f={0};path pin={.s=s->s,.hist=s->hist},extra={0},special[3];soa_put(&f,&pin,0);soa_key old[SOA_LANES+1]={{.hist=s->hist}},keys[SOA_LANES+1];unsigned n=1;int pinned=s->retain_n!=0;
#ifdef SOA_REUSE_PIN
 unsigned pin_idx=0;
#endif
 for(unsigned depth=0;depth<c->h;depth++){
  unsigned m=n<SOA_LANES?n:SOA_LANES,nb=0;soa_vec v=vdset(x[depth]);for(unsigned j=0;j<8;j++)v=v+vdset(c->c.a[j])*f.s[j];
  soa_vec base=(f.s[0]-vdset(c->c.g[0])*f.s[1])+vdset(x[depth]);soa_vec common[8],scaled[8],row[8],sq[8];
  __mmask8 valid=(__mmask8)((1u<<m)-1)&abs_le(v,c->c.v_cap);
  for(unsigned j=1;j<8;j++){
   common[j]=f.s[j]+f.s[j-1];if(!(j&1))common[j]=common[j]-vdset(c->c.g[j/2])*f.s[j+1];
   valid&=abs_le(common[j],c->c.cap[j]);scaled[j]=vdset(c->c.a[j])*common[j];row[j]=vdset(c->L[0][j])*scaled[j];
  }
#ifdef BEAM_PHASED
  unsigned rows=phase_rows(c,depth);for(unsigned j=1;j<8;j++){soa_vec a=vdset(0.);if(j<rows){for(unsigned k=j;k<8;k++)a=a+vdset(c->L[j][k])*scaled[k];}else a=vdset(c->L[j][j])*scaled[j];sq[j]=a*a;}
#elif defined(SOA_SPARSE)
  for(unsigned j=1;j<8&&j<c->diagonal_from;j++){soa_vec a=vdset(0.);for(unsigned k=j;k<8;k++)a=a+vdset(c->L[j][k])*scaled[k];sq[j]=a*a;}
  for(unsigned j=c->diagonal_from;j<8;j++){soa_vec a=vdset(c->L[j][j])*scaled[j];sq[j]=a*a;}
#elif defined(BEAM_LOW)
  for(unsigned j=1;j<8&&j<c->active_rows;j++){soa_vec a=vdset(0.);for(unsigned k=j;k<8;k++)a=a+vdset(c->L[j][k])*scaled[k];sq[j]=a*a;}
  for(unsigned j=c->active_rows;j<8;j++)sq[j]=vdset(0.);
#else
  for(unsigned j=1;j<8;j++){soa_vec a=vdset(0.);for(unsigned k=j;k<8;k++)a=a+vdset(c->L[j][k])*scaled[k];sq[j]=a*a;}
#endif
  soa_vec d[2],cost[2],se[2],te[2],ce[2],ct[2];double rk[2][SOA_LANES];__mmask8 ok[2];
  for(unsigned bit=0;bit<2;bit++){
   double y=bit?1.:-1.;d[bit]=base-vdset(y);soa_vec e=vdset(y)-v;
   cost[bit]=(f.cost+e*e)+(vdset(c->dcpen)*d[bit])*d[bit];
   soa_vec a=vdset(0.);a=a+vdset(c->L[0][0])*(vdset(c->c.a[0])*d[bit]);for(unsigned k=1;k<8;k++)a=a+row[k];
   soa_vec en=vdset(0.);en=en+a*a;for(unsigned k=1;k<8;k++)en=en+sq[k];
   soa_vec r=cost[bit]+vdset(c->term)*en;
   se[bit]=f.se+e;te[bit]=f.te+e*vdset((double)(2*depth+1)-c->h);ce[bit]=f.ce;ct[bit]=f.ct;
   if(depth<c->commit){ce[bit]=f.ce+e;ct[bit]=f.ct+e*vdset((double)(2*depth+1)-c->commit);}
   r=r+(vdset(c->pw_h)*se[bit])*se[bit];r=r+(vdset(c->pw_c)*ce[bit])*ce[bit];r=r+(vdset(c->tw_h)*te[bit])*te[bit];r=r+(vdset(c->tw_c)*ct[bit])*ct[bit];VSTORE(rk[bit],r);
   ok[bit]=valid&abs_le(d[bit],c->c.cap[0])&abs_le(r,DBL_MAX);
  }
#ifdef BEAM_PHASED
  __mmask8 nextok0[2]={0},nextok1[2]={0};const int check=phase_check_next(c,depth);
  if(check){
   __mmask8 shared=(__mmask8)((1u<<m)-1);for(unsigned j=2;j<8;j++){soa_vec z=common[j]+common[j-1];if(!(j&1))z=z-vdset(c->c.g[j/2])*common[j+1];shared&=abs_le(z,c->c.cap[j]);}
   for(unsigned bit=0;bit<2;bit++){
    soa_vec nv=vdset(x[depth+1]);nv=nv+vdset(c->c.a[0])*d[bit];for(unsigned j=1;j<8;j++)nv=nv+vdset(c->c.a[j])*common[j];
    __mmask8 valid2=shared&abs_le(nv,c->c.v_cap)&abs_le(common[1]+d[bit],c->c.cap[1]);
    soa_vec nb=(d[bit]-vdset(c->c.g[0])*common[1])+vdset(x[depth+1]);
    nextok0[bit]=valid2&abs_le(nb-vdset(-1.),c->c.cap[0]);nextok1[bit]=valid2&abs_le(nb-vdset(1.),c->c.cap[0]);ok[bit]&=nextok0[bit]|nextok1[bit];
   }
  }
#endif
  *nodes+=2*n;
#ifdef SOA_MASK_INSERT
  soa_rankset ranks;soa_rankset_init(&ranks);
#define SOA_ADD(k) soa_rankset_insert(&ranks,c->width,(k))
#else
#define SOA_ADD(k) soa_insert(keys,&nb,c->width,(k))
#endif
#ifdef SOA_REUSE_PIN
  const int track=pinned&&depth<s->retain_n;unsigned pinbit=track?getbit(s->retained,depth):0;soa_key pkey={0};int pvalid=0;
#endif
  for(unsigned l=0;l<m;l++)for(unsigned bit=0;bit<2;bit++)if(ok[bit]&(1u<<l)){
   soa_key k=old[l];k.hist=((k.hist<<1)|bit)&PMASK;unsigned pc=pop(k.hist);if(position+depth>=27&&(pc<4||pc>24))continue;
#ifdef BEAM_PHASED
   if(check&&position+depth+1>=27){unsigned np=pop((k.hist<<1)&PMASK);if(!((nextok0[bit]&(1u<<l))&&np>=4&&np<=24)&&!((nextok1[bit]&(1u<<l))&&np+1>=4&&np+1<=24))continue;}
#endif
   k.rank=rk[bit][l];k.src=l+SOA_LANES*bit;setbit(k.bits,depth,bit);
#ifdef SOA_REUSE_PIN
   if(track&&l==pin_idx&&bit==pinbit){pkey=k;pvalid=1;}
#endif
   SOA_ADD(k);
  }
  if(n==SOA_LANES+1){unsigned mask=child_pair(c,&extra,x[depth],position,depth,special);for(unsigned bit=0;bit<2;bit++)if(mask&(1u<<bit)){
   path *p=special+bit;
#ifdef BEAM_PHASED
   if(check&&!next_viable(c,p,x[depth+1],position+depth+1))continue;
#endif
   soa_key k={.rank=p->rank,.bits={p->bits[0],p->bits[1]},.hist=p->hist,.src=2*SOA_LANES+bit};
#ifdef SOA_REUSE_PIN
   if(track&&pin_idx==SOA_LANES&&bit==pinbit){pkey=k;pvalid=1;}
#endif
   SOA_ADD(k);
  }}
#undef SOA_ADD
#ifdef SOA_MASK_INSERT
  nb=soa_rankset_finish(&ranks,keys);
#endif
#ifdef BEAM_GAP
  if(nb>c->min_width){double cutoff=keys[0].rank+c->rank_slack;while(nb>c->min_width&&keys[nb-1].rank>cutoff)nb--;}
#endif
#ifdef SOA_REUSE_PIN
  if(track){(*nodes)++;if(pvalid){unsigned j=0;while(j<nb&&(keys[j].bits[0]!=pkey.bits[0]||keys[j].bits[1]!=pkey.bits[1]))j++;pin_idx=j;if(j==nb)keys[nb++]=pkey;}else pinned=0;}
#else
  if(pinned&&depth<s->retain_n){(*nodes)++;if(child(c,&pin,x[depth],position,depth,getbit(s->retained,depth),special+2)){
   pin=special[2];int seen=0;for(unsigned j=0;j<nb;j++)if(keys[j].bits[0]==pin.bits[0]&&keys[j].bits[1]==pin.bits[1])seen=1;
   if(!seen)keys[nb++]=(soa_key){.rank=pin.rank,.bits={pin.bits[0],pin.bits[1]},.hist=pin.hist,.src=2*SOA_LANES+2};
  }else pinned=0;}
#endif
  if(!nb){*failed_depth=depth;return 0;}
  if(depth+1==c->h){unsigned best=0;for(unsigned j=1;j<nb;j++)if(soa_before(keys+j,keys+best))best=j;result[0]=keys[best].bits[0];result[1]=keys[best].bits[1];return 1;}
#ifdef SOA_REUSE_PIN
  if(nb==SOA_LANES+1){const soa_key *k=keys+SOA_LANES;if(k->src<2*SOA_LANES){const unsigned bit=k->src/SOA_LANES,l=k->src%SOA_LANES;soa_front childf=f;childf.s[0]=d[bit];for(unsigned j=1;j<8;j++)childf.s[j]=common[j];childf.cost=cost[bit];childf.se=se[bit];childf.te=te[bit];childf.ce=ce[bit];childf.ct=ct[bit];extra=soa_extract(&childf,k,l);}else extra=special[k->src-2*SOA_LANES];}
#endif
  uint64_t indices[SOA_LANES]={0};unsigned take=nb<SOA_LANES?nb:SOA_LANES;for(unsigned j=0;j<take;j++)if(keys[j].src<2*SOA_LANES)indices[j]=keys[j].src;
  soa_ivec idx=VLOADI((const soa_ivec *)indices);f.s[0]=soa_pick(d[0],d[1],idx);for(unsigned j=1;j<8;j++)f.s[j]=VPERM(idx,common[j]);
  f.cost=soa_pick(cost[0],cost[1],idx);f.se=soa_pick(se[0],se[1],idx);f.te=soa_pick(te[0],te[1],idx);f.ce=soa_pick(ce[0],ce[1],idx);f.ct=soa_pick(ct[0],ct[1],idx);
  for(unsigned j=0;j<take;j++)if(keys[j].src>=2*SOA_LANES)soa_put(&f,special+keys[j].src-2*SOA_LANES,j);
#ifndef SOA_REUSE_PIN
  if(nb==SOA_LANES+1)extra=special[2]; /* only a pinned suffix may be extra */
#endif
  memcpy(old,keys,nb*sizeof(soa_key));n=nb;
 }
 return 0;
}
#undef plan
#define plan plan_soa
