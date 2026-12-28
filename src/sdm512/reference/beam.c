/* Research overlap controller for the eight-state recurrence. The shared
 * native source is included to preserve exact arithmetic and fixture order.
 * No recovery, re-search after exhaustion, or substitute output. */
#define main native_greedy_entry
#include "native.c"
#undef main
#define HMAX 128u
#define WMAX 32u
#define PMASK UINT32_C(0xfffffff)
typedef struct {config c;unsigned h,commit,width;
#ifdef BEAM_DIVERSE
 unsigned diversity_bits;
#endif
#ifdef BEAM_DEFERRED
 unsigned deferred_limit;
#endif
 double L[8][8],term,dcpen,pw,tw,pw_h,pw_c,tw_h,tw_c;
#ifdef BEAM_FACTOR
 double factor_d[HMAX],factor_k[HMAX][12];
#if defined(BEAM_R9_GUARDED) || defined(BEAM_R10_GUARD)
 double safe8[8];
#endif
#ifdef BEAM_PERIODIC
 unsigned branch_stride;
#endif
#endif
#ifdef BEAM_TEACHER
 double teacher[10];
#endif
#ifdef BEAM_ENSEMBLE
 double ensemble[8][10],correction[8];
#endif
#ifdef BEAM_BLOCK
 unsigned block_stride;
#ifdef BEAM_VIABILITY
 unsigned viability_steps, viability_cadence;
#endif
#endif
#ifdef BEAM_PHASED
 unsigned rank_stride, interim_rows, viability_stride;
#endif
#ifdef BEAM_GAP
 unsigned min_width;double rank_slack;
#endif
#ifdef BEAM_BLEND
 double blend_a[8],blend_tau;
#endif
#ifdef BEAM_DISCREPANCY
 unsigned target_paths; double depth_bias;
#endif
#ifdef SOA_SPARSE
 unsigned diagonal_from;
#endif
#ifdef BEAM_LOW
 unsigned active_rows;
#endif
} beam_cfg;
typedef struct {state s;double cost,rank,se,te,ce,ct;uint32_t hist;uint64_t bits[2];} path;
typedef struct {state s;uint32_t hist;unsigned retain_n;uint64_t retained[2];} beam_state;
static unsigned getbit(const uint64_t b[2],unsigned i){return (unsigned)((b[i/64]>>(i%64))&1u);}
static void setbit(uint64_t b[2],unsigned i,unsigned bit){if(bit)b[i/64]|=UINT64_C(1)<<(i%64);}
static unsigned pop(uint32_t x){return (unsigned)__builtin_popcount(x);}
static int precedes(const path *a,const path *b){return a->rank<b->rank||(a->rank==b->rank&&(a->bits[1]<b->bits[1]||(a->bits[1]==b->bits[1]&&a->bits[0]<b->bits[0])));}
static double potential(const beam_cfg *c,const state *s){double z[8];for(unsigned j=0;j<8;j++)z[j]=c->c.a[j]*s->s[j];double e=0.;for(unsigned j=0;j<8;j++){double a=0.;for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*z[k];e=e+a*a;}return e;}
#ifdef BEAM_PHASED
/* At declared phase boundaries and the horizon endpoint, evaluate the full
 * triangular objective. Intermediate depths retain all eight coordinates,
 * replacing only trailing rows by their diagonal terms. This is a new
 * ranking policy, not a numerical-equivalence optimization. */
static inline unsigned phase_rows(const beam_cfg *c,unsigned depth){
 return ((depth+1)%c->rank_stride==0||depth+1==c->h||depth+1==c->commit)?8:c->interim_rows;
}
static double phase_potential(const beam_cfg *c,const state *s,unsigned depth){
 unsigned rows=phase_rows(c,depth);double z[8],e=0.;for(unsigned j=0;j<8;j++)z[j]=c->c.a[j]*s->s[j];
 for(unsigned j=0;j<8;j++){double a=0.;if(j<rows){for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*z[k];}else a=c->L[j][j]*z[j];e=e+a*a;}return e;
}
/* Necessary, not sufficient, condition for completing the current horizon:
 * at least one next bit must obey the actual binary64 recurrence, v cap,
 * physical bounds and population bound. A failed test proves that the
 * prefix cannot be extended even one sample. Never test beyond horizon. */
static inline int phase_check_next(const beam_cfg *c,unsigned depth){return c->viability_stride&&depth+1<c->h&&(depth+1)%c->viability_stride==0;}
static inline int next_viable(const beam_cfg *c,const path *p,double x,uint64_t pos){
 double v=qvalue(&c->c,&p->s,x);if(!(fabs(v)<=c->c.v_cap))return 0;
 for(unsigned bit=0;bit<2;bit++){state t=advance(&c->c,&p->s,x,bit?1:-1);if(!legal(&c->c,&t))continue;unsigned n=pop(((p->hist<<1)|bit)&PMASK);if(pos>=27&&(n<4||n>24))continue;return 1;}return 0;
}
#endif
#ifdef BEAM_FULL_COMMIT
#define COMMIT_INVALID(c) ((c)->commit!=(c)->h)
#else
#define COMMIT_INVALID(c) ((c)->commit>=(c)->h)
#endif
static void read_beam(beam_cfg *c,const char *p){FILE *f=fopen(p,"r");if(!f)die("beam cfg missing");for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",c->c.a+j)!=1||!isfinite(c->c.a[j]))die("a");for(unsigned j=0;j<4;j++)if(fscanf(f,"%la",c->c.g+j)!=1||!isfinite(c->c.g[j])||c->c.g[j]<0)die("g");for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",c->c.cap+j)!=1||!isfinite(c->c.cap[j])||c->c.cap[j]<=0)die("cap");if(fscanf(f,"%la %u %u %u %la %la",&c->c.v_cap,&c->h,&c->commit,&c->width,&c->term,&c->dcpen)!=6||!isfinite(c->c.v_cap)||c->c.v_cap<=0||c->h>HMAX||c->commit<8||c->commit%8||COMMIT_INVALID(c)||c->width<1||c->width>WMAX||!isfinite(c->term)||c->term<0||!isfinite(c->dcpen)||c->dcpen<0)die("beam params");for(unsigned j=0;j<8;j++)for(unsigned k=0;k<8;k++)if(fscanf(f,"%la",&c->L[j][k])!=1||!isfinite(c->L[j][k])||(k<j&&c->L[j][k]!=0.))die("potential");
#ifdef SOA_SPARSE
 /* A valid child has finite scaled coordinates. Skipping zero tail terms
  * cannot change a squared row sum, including a signed-zero result. */
 for(unsigned j=0;j<8;j++)if(!isfinite(c->c.a[j]*c->c.cap[j]))die("scaled bound");
 c->diagonal_from=8;while(c->diagonal_from>1){unsigned j=c->diagonal_from-1;int diagonal=1;for(unsigned k=j+1;k<8;k++)if(c->L[j][k]!=0.)diagonal=0;if(!diagonal)break;c->diagonal_from--;}
#endif
#ifdef BEAM_LOW
 for(unsigned j=0;j<8;j++)if(!isfinite(c->c.a[j]*c->c.cap[j]))die("scaled bound");
 c->active_rows=8;while(c->active_rows>1){unsigned j=c->active_rows-1;int nonzero=0;for(unsigned k=j;k<8;k++)if(c->L[j][k]!=0.)nonzero=1;if(nonzero)break;c->active_rows--;}
#endif
#ifdef BEAM_PROJECTION
 if(fscanf(f,"%la %la",&c->pw,&c->tw)!=2||!isfinite(c->pw)||!isfinite(c->tw)||c->pw<0.||c->tw<0.)die("projection weights");
 c->pw_h=c->pw/c->h;c->pw_c=c->pw/c->commit;c->tw_h=c->tw*3./(c->h*((double)c->h*c->h-1.));c->tw_c=c->tw*3./(c->commit*((double)c->commit*c->commit-1.));
#endif
#ifdef BEAM_DEFERRED
 if(fscanf(f,"%u",&c->deferred_limit)!=1||c->deferred_limit<1||c->deferred_limit>64)die("deferred limit");
#endif
#ifdef BEAM_DIVERSE
 if(fscanf(f,"%u",&c->diversity_bits)!=1||c->diversity_bits<1||c->diversity_bits>5)die("diversity bits");
#endif
#ifdef BEAM_BLEND
 for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",c->blend_a+j)!=1||!isfinite(c->blend_a[j]))die("blend coefficients");
 if(fscanf(f,"%la",&c->blend_tau)!=1||!isfinite(c->blend_tau)||c->blend_tau<=0.||!isfinite(c->blend_tau*c->blend_tau))die("blend tau");
#endif
#ifdef BEAM_DISCREPANCY
 if(fscanf(f,"%u %la",&c->target_paths,&c->depth_bias)!=2||c->target_paths<1||c->target_paths>4||!isfinite(c->depth_bias)||c->depth_bias<0.)die("discrepancy parameters");
#endif
#ifdef BEAM_GAP
 if(fscanf(f,"%u %la",&c->min_width,&c->rank_slack)!=2||c->min_width<1||c->min_width>c->width||c->width>8||!isfinite(c->rank_slack)||c->rank_slack<0.)die("gap parameters");
#endif
#ifdef BEAM_PHASED
 if(fscanf(f,"%u %u %u",&c->rank_stride,&c->interim_rows,&c->viability_stride)!=3||c->rank_stride<1||c->rank_stride>HMAX||c->interim_rows<1||c->interim_rows>8||c->viability_stride>HMAX||c->width>8)die("phase parameters");
 for(unsigned j=0;j<8;j++)if(!isfinite(c->c.a[j]*c->c.cap[j])||c->L[j][j]<=0.)die("phase diagonal/bound");
#endif
#ifdef BEAM_BLOCK
 if(fscanf(f,"%u",&c->block_stride)!=1||c->block_stride<1||c->block_stride>3||c->width>8)die("block parameters");
#endif
#ifdef BEAM_FACTOR
 for(unsigned j=0;j<c->h;j++){
  if(fscanf(f,"%la",c->factor_d+j)!=1||!isfinite(c->factor_d[j])||c->factor_d[j]<1.)die("factor d");
  for(unsigned k=0;k<12;k++)if(fscanf(f,"%la",&c->factor_k[j][k])!=1||!isfinite(c->factor_k[j][k]))die("factor k");
 }
#endif
#ifdef BEAM_FACTOR_PURE
 /* All moment coefficients must be exactly zero. With |e| <= v_cap+1
  * and H<=128, every omitted sum is bounded by H^2*(v_cap+1). */
 if(c->pw!=0.||c->tw!=0.||c->c.v_cap>DBL_MAX/(4.*HMAX*HMAX)||c->block_stride!=1||c->width>7)die("pure-factor policy mismatch");
 for(unsigned j=0;j<c->h;j++)for(unsigned k=8;k<12;k++)if(c->factor_k[j][k]!=0.)die("nonzero projection coefficient");
#endif
#if defined(BEAM_R9_BOUNDED) || defined(BEAM_R9_FOUR) || defined(BEAM_R9_FOURNET) || defined(BEAM_R9_GUARDED)
 /* Legal parents have |s| <= cap. With a, cap, k, d, v_cap <= 2^100,
  * each scaled coordinate <= 2^200, each rank dot-product term <= 2^300,
  * |t| <= 2^304 and |q| <= 2^305. Each squared cost increment <= 2^710;
  * at most 128 additions (even with rounding) stay far below DBL_MAX.
  * Cost-finiteness checks on legal children are therefore redundant.
  * The ordinary physical and population checks are unchanged. */
 if(c->c.v_cap>0x1p100)die("bounded factor v cap");
 for(unsigned j=0;j<8;j++)if(fabs(c->c.a[j])>0x1p100||c->c.cap[j]>0x1p100)die("bounded factor state");
 for(unsigned j=0;j<c->h;j++){if(c->factor_d[j]>0x1p100)die("bounded factor d");for(unsigned k=0;k<8;k++)if(fabs(c->factor_k[j][k])>0x1p100)die("bounded factor k");}
#endif
#if defined(BEAM_R9_FOUR) || defined(BEAM_R9_FOURNET) || defined(BEAM_R9_GUARDED)
 if(c->width>4)die("four-lane width");
#endif
#if defined(BEAM_R9_GUARDED) || defined(BEAM_R10_GUARD)
 /* Conservative increment bound for high state j, from legal neighbors.
  * Only enable with normal caps in [2^-100,2^100] and bounded g. The
  * upward-rounded p bounds the sum of the absolute neighbor terms.
  * A positive threshold implies p < cap/16. Two rounded additions
  * then contribute < 2^-49*cap in absolute rounding error; product
  * rounding is covered by the upward-rounded m. 2*p+error is a strict
  * upper increment bound, including underflow. Subtract eight such
  * increments downward. The proof is inductive over all legal children. */
 int proof=1;for(unsigned j=0;j<8;j++)if(c->c.cap[j]<0x1p-100||c->c.cap[j]>0x1p100)proof=0;
 for(unsigned j=0;j<4;j++)if(c->c.g[j]>0x1p100)proof=0;
 for(unsigned j=2;j<8;j++){
  c->safe8[j]=-1.;if(!proof)continue;
  double m=(j&1)?0.:nextafter(c->c.g[j/2]*c->c.cap[j+1],INFINITY);
  double p=nextafter(c->c.cap[j-1]+m,INFINITY);
  double inc=nextafter(2.*p+0x1p-49*c->c.cap[j],INFINITY);
  c->safe8[j]=nextafter(c->c.cap[j]-8.*inc,-INFINITY);
 }
#ifdef BEAM_R11_LOWGUARD
 /* Low-state guard for the actual ordered recurrence. For each legal
  * parent, the rounded product is bounded upward by m; p bounds the
  * exact increment before rounding the three adds/subtracts. If p is
  * less than cap/4, all intermediates have magnitude < 2*cap; each
  * rounded add/subtract has absolute error <= 2^-52*cap (including
  * subnormal results, given the normal cap lower bound). Four ulps
  * of this bound plus outward-rounded arithmetic are conservative. */
 for(unsigned j=0;j<2;j++){
  c->safe8[j]=-1.;if(!proof)continue;
  double p=j?c->c.cap[0]:nextafter(nextafter(c->c.g[0]*c->c.cap[1],INFINITY)+1.5,INFINITY);
  if(!(p<c->c.cap[j]*.25))continue;
  double inc=nextafter(p+0x1p-49*c->c.cap[j],INFINITY);
  c->safe8[j]=nextafter(c->c.cap[j]-8.*inc,-INFINITY);
 }
#endif
#endif
#ifdef BEAM_R10_LANES
 /* Only the factorized, one-step, overlapping policy with room for a
  * retained extra lane is admitted. No decision-policy change. */
 if(c->block_stride!=1||c->width>7)die("r10 overlap layout");
#ifdef BEAM_R11_TAIL
 /* These two moments cannot affect any tail rank. Their finite zero
  * products add signed zero to an ordered sum beginning at +0. Under
  * RN with gradual underflow such a sum cannot become -0. */
 for(unsigned j=c->commit;j<c->h;j++)if(c->factor_k[j][10]!=0.||c->factor_k[j][11]!=0.)die("nonzero tail projection");
#endif
#ifdef BEAM_R10_BOUNDED
 /* |e| <= 2^101, |moment| <= 2^116 (H<=128); all k,d,a,cap
  * <= 2^100. |scaled state| <= 2^201, |t| < 2^307;
  * |q| < 2^308, increment < 2^718 and total < 2^726.
  * These loose powers of two include binary64 rounding headroom. */
 if(c->c.v_cap>0x1p100)die("r10 bounded v cap");
 for(unsigned j=0;j<8;j++)if(fabs(c->c.a[j])>0x1p100||c->c.cap[j]>0x1p100)die("r10 bounded state");
 for(unsigned j=0;j<c->h;j++){if(c->factor_d[j]>0x1p100)die("r10 bounded d");for(unsigned k=0;k<12;k++)if(fabs(c->factor_k[j][k])>0x1p100)die("r10 bounded k");}
#endif
#endif
#ifdef BEAM_PERIODIC
 if(fscanf(f,"%u",&c->branch_stride)!=1||c->branch_stride<2||c->branch_stride>HMAX||c->width<2||c->width>6||(c->width&1)||c->block_stride!=1)die("periodic parameters");
#endif
#ifdef BEAM_VIABILITY
 if(fscanf(f,"%u %u",&c->viability_steps,&c->viability_cadence)!=2||c->viability_steps>8||c->viability_steps<1||c->viability_cadence<1||c->viability_cadence>HMAX)die("viability parameters");
#endif
#ifdef BEAM_TEACHER
 for(unsigned j=0;j<10;j++)if(fscanf(f,"%la",c->teacher+j)!=1||!isfinite(c->teacher[j]))die("teacher coefficient");
#endif
#ifdef BEAM_ENSEMBLE
 if(c->width>8)die("ensemble width");
 for(unsigned j=0;j<c->width;j++){
  for(unsigned k=0;k<10;k++)if(fscanf(f,"%la",&c->ensemble[j][k])!=1||!isfinite(c->ensemble[j][k]))die("ensemble coefficient");
  if(fscanf(f,"%la",c->correction+j)!=1||!isfinite(c->correction[j])||c->correction[j]<0.)die("ensemble correction");
 }
#endif
 char extra;if(fscanf(f," %c",&extra)!=EOF||ferror(f)||fclose(f))die("beam cfg tail");}
#ifdef BEAM_PROJECTION
static inline double project_rank(const beam_cfg *c,const path *p,path *r,unsigned depth,double e,double base){
 r->se=p->se+e;r->te=p->te+e*((double)(2*depth+1)-c->h);r->ce=p->ce;r->ct=p->ct;
 if(depth<c->commit){r->ce=p->ce+e;r->ct=p->ct+e*((double)(2*depth+1)-c->commit);}
 double v=base;v=v+c->pw_h*r->se*r->se;v=v+c->pw_c*r->ce*r->ce;v=v+c->tw_h*r->te*r->te;v=v+c->tw_c*r->ct*r->ct;return v;
}
#endif
static int child(const beam_cfg *c,const path *p,double x,uint64_t position,unsigned depth,unsigned bit,path *r){
 double v=qvalue(&c->c,&p->s,x);if(!(fabs(v)<=c->c.v_cap))return 0;int y=bit?1:-1;*r=*p;r->s=advance(&c->c,&p->s,x,y);if(!legal(&c->c,&r->s))return 0;r->hist=((p->hist<<1)|bit)&PMASK;if(position+depth>=27&&(pop(r->hist)<4||pop(r->hist)>24))return 0;double e=y-v;double dc=r->s.s[0];r->cost=p->cost+e*e+c->dcpen*dc*dc;
#ifdef BEAM_PHASED
 r->rank=r->cost+c->term*phase_potential(c,&r->s,depth);
#else
 r->rank=r->cost+c->term*potential(c,&r->s);
#endif
#ifdef BEAM_PROJECTION
 r->rank=project_rank(c,p,r,depth,e,r->rank);
#endif
 if(!isfinite(r->rank))return 0;
 setbit(r->bits,depth,bit);return 1;
}
#ifdef BEAM_FAST
/* Pairwise common work, with original arithmetic order for both children.
 * Only state 0 and row 0 of the triangular potential depend on the bit.
 * Every per-child operation, tie, and selection key remains unchanged. */
static inline __attribute__((unused)) unsigned child_pair(const beam_cfg *c,const path *p,double x,uint64_t position,unsigned depth,path r[2]){
 const double v=qvalue(&c->c,&p->s,x);if(!(fabs(v)<=c->c.v_cap))return 0;
 const double *z=p->s.s,*g=c->c.g;state common;
 const double base=(z[0]-g[0]*z[1])+x;
 common.s[0]=0.;common.s[1]=z[1]+z[0];common.s[2]=(z[2]+z[1])-g[1]*z[3];common.s[3]=z[3]+z[2];common.s[4]=(z[4]+z[3])-g[2]*z[5];common.s[5]=z[5]+z[4];common.s[6]=(z[6]+z[5])-g[3]*z[7];common.s[7]=z[7]+z[6];
 double scaled[8],sq[8],row[8];for(unsigned j=1;j<8;j++){if(!(fabs(common.s[j])<=c->c.cap[j]))return 0;scaled[j]=c->c.a[j]*common.s[j];row[j]=c->L[0][j]*scaled[j];}
 
#ifdef BEAM_PHASED
 unsigned rows=phase_rows(c,depth);for(unsigned j=1;j<8;j++){double a=0.;if(j<rows){for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*scaled[k];}else a=c->L[j][j]*scaled[j];sq[j]=a*a;}
#elif defined(BEAM_LOW)
 for(unsigned j=1;j<8&&j<c->active_rows;j++){double a=0.;for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*scaled[k];sq[j]=a*a;}for(unsigned j=c->active_rows;j<8;j++)sq[j]=0.;
#else
 for(unsigned j=1;j<8;j++){double a=0.;for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*scaled[k];sq[j]=a*a;}
#endif
 unsigned mask=0;
 for(unsigned bit=0;bit<2;bit++){
  int y=bit?1:-1;double d=base-(double)y;if(!(fabs(d)<=c->c.cap[0]))continue;
  uint32_t hist=((p->hist<<1)|bit)&PMASK;if(position+depth>=27&&(pop(hist)<4||pop(hist)>24))continue;
  double e=y-v,cost=p->cost+e*e+c->dcpen*d*d;
  double a=0.;a=a+c->L[0][0]*(c->c.a[0]*d);for(unsigned k=1;k<8;k++)a=a+row[k];double en=0.;en=en+a*a;for(unsigned k=1;k<8;k++)en=en+sq[k];double rank=cost+c->term*en;
  r[bit]=*p;r[bit].s=common;r[bit].s.s[0]=d;r[bit].hist=hist;r[bit].cost=cost;r[bit].rank=rank;
#ifdef BEAM_PROJECTION
  r[bit].rank=project_rank(c,p,r+bit,depth,e,rank);
#endif
  if(!isfinite(r[bit].rank))continue;
  setbit(r[bit].bits,depth,bit);mask|=1u<<bit;
 }
 return mask;
}
#endif
#ifndef BEAM_INDEX
static void insert(path *b,unsigned *nb,unsigned w,const path *p){unsigned j=*nb;if(j==w){if(!precedes(p,b+j-1))return;j--;}else (*nb)++;while(j&&precedes(p,b+j-1)){b[j]=b[j-1];j--;}b[j]=*p;}
#endif
#ifdef BEAM_INDEX
/* Rank lightweight indices rather than moving full trajectories through an
 * insertion-sorted frontier. Stable insertion and original key/tie semantics. */
static void insert_index(const path *pool,unsigned *idx,unsigned *nb,unsigned w,unsigned p){
 unsigned j=*nb;if(j==w){if(!precedes(pool+p,pool+idx[j-1]))return;j--;}else (*nb)++;
 while(j&&precedes(pool+p,pool+idx[j-1])){idx[j]=idx[j-1];j--;}idx[j]=p;
}
#ifdef BEAM_VECTOR
/* Vector lanes are independent parent trajectories, never a reduction over
 * physical states. Each lane reproduces the R1 operation order. */
#ifndef LANES
#define LANES 4
#endif
typedef double vd __attribute__((vector_size(8*LANES)));
typedef union {vd v;double a[LANES];} lanes;
static vd broadcast(double x){vd r;for(unsigned j=0;j<LANES;j++)r[j]=x;return r;}
static unsigned vector_children(const beam_cfg *c,const path *const *parents,unsigned n,double x,uint64_t pos,unsigned depth,path *pool,unsigned *idx,unsigned *nb){
 lanes z[8],v,common[8],scaled[8],row[8],sq[8],base,pcost,pse,pte,pce,pct;
 for(unsigned l=0;l<LANES;l++){
  const path *p=parents[l<n?l:0];for(unsigned j=0;j<8;j++)z[j].a[l]=p->s.s[j];
  pcost.a[l]=p->cost;pse.a[l]=p->se;pte.a[l]=p->te;pce.a[l]=p->ce;pct.a[l]=p->ct;
 }
 v.v=broadcast(x);for(unsigned j=0;j<8;j++)v.v=v.v+broadcast(c->c.a[j])*z[j].v;
 base.v=(z[0].v-broadcast(c->c.g[0])*z[1].v)+broadcast(x);
 for(unsigned j=1;j<8;j++){
  common[j].v=z[j].v+z[j-1].v;
  if(j%2==0)common[j].v=common[j].v-broadcast(c->c.g[j/2])*z[j+1].v;
  scaled[j].v=broadcast(c->c.a[j])*common[j].v;row[j].v=broadcast(c->L[0][j])*scaled[j].v;
 }
 
#ifdef BEAM_LOW
 for(unsigned j=1;j<8&&j<c->active_rows;j++){vd a=broadcast(0.);for(unsigned k=j;k<8;k++)a=a+broadcast(c->L[j][k])*scaled[k].v;sq[j].v=a*a;}
 for(unsigned j=c->active_rows;j<8;j++)sq[j].v=broadcast(0.);
#else
 for(unsigned j=1;j<8;j++){vd a=broadcast(0.);for(unsigned k=j;k<8;k++)a=a+broadcast(c->L[j][k])*scaled[k].v;sq[j].v=a*a;}
#endif
 lanes d[2],cost[2],rank[2],se[2],te[2],ce[2],ct[2];
 for(unsigned bit=0;bit<2;bit++){
  double y=bit?1.:-1.;d[bit].v=base.v-broadcast(y);vd e=broadcast(y)-v.v;
  cost[bit].v=(pcost.v+e*e)+(broadcast(c->dcpen)*d[bit].v)*d[bit].v;
  vd a=broadcast(0.);a=a+broadcast(c->L[0][0])*(broadcast(c->c.a[0])*d[bit].v);
  for(unsigned k=1;k<8;k++)a=a+row[k].v;
  vd en=broadcast(0.);en=en+a*a;for(unsigned k=1;k<8;k++)en=en+sq[k].v;
  vd r=cost[bit].v+broadcast(c->term)*en;
  se[bit].v=pse.v+e;te[bit].v=pte.v+e*broadcast((double)(2*depth+1)-c->h);
  ce[bit].v=pce.v;ct[bit].v=pct.v;
  if(depth<c->commit){ce[bit].v=pce.v+e;ct[bit].v=pct.v+e*broadcast((double)(2*depth+1)-c->commit);}
  r=r+(broadcast(c->pw_h)*se[bit].v)*se[bit].v;r=r+(broadcast(c->pw_c)*ce[bit].v)*ce[bit].v;
  r=r+(broadcast(c->tw_h)*te[bit].v)*te[bit].v;r=r+(broadcast(c->tw_c)*ct[bit].v)*ct[bit].v;rank[bit].v=r;
 }
 /* Original parent-major, bit-minor insertion order. Invalid children
  * are never candidates even though their arithmetic was evaluated. */
 unsigned used=0;
 for(unsigned l=0;l<n;l++){
  const path *p=parents[l];if(!(fabs(v.a[l])<=c->c.v_cap))continue;
  int valid=1;for(unsigned j=1;j<8;j++)if(!(fabs(common[j].a[l])<=c->c.cap[j]))valid=0;
  if(!valid)continue;
  for(unsigned bit=0;bit<2;bit++){
   if(!(fabs(d[bit].a[l])<=c->c.cap[0])||!isfinite(rank[bit].a[l]))continue;
   uint32_t hist=((p->hist<<1)|bit)&PMASK;unsigned pc=pop(hist);if(pos+depth>=27&&(pc<4||pc>24))continue;
   path *r=pool+used;r->s.s[0]=d[bit].a[l];for(unsigned j=1;j<8;j++)r->s.s[j]=common[j].a[l];
   r->cost=cost[bit].a[l];r->rank=rank[bit].a[l];r->se=se[bit].a[l];r->te=te[bit].a[l];r->ce=ce[bit].a[l];r->ct=ct[bit].a[l];r->hist=hist;
   r->bits[0]=p->bits[0];r->bits[1]=p->bits[1];setbit(r->bits,depth,bit);
   /* pool is local to caller; index insertion happens there. */
   used++;
  }
 }
 (void)idx;(void)nb;return used;
}
#endif
#ifdef BEAM_LAZY
/* Strict lower-bound pruning. All subsequent terms are nonnegative, and
 * correctly rounded addition is monotone. A strict > comparison preserves
 * ties, including the lexicographic bit tie-break. Pinned lane is unpruned. */
static unsigned lazy_pair(const beam_cfg *c,const path *p,double x,uint64_t position,unsigned depth,path r[2],double cutoff){
 const double v=qvalue(&c->c,&p->s,x);if(!(fabs(v)<=c->c.v_cap))return 0;
 const double *z=p->s.s,*g=c->c.g;state common;
 const double base=(z[0]-g[0]*z[1])+x;
 common.s[0]=0.;common.s[1]=z[1]+z[0];common.s[2]=(z[2]+z[1])-g[1]*z[3];common.s[3]=z[3]+z[2];common.s[4]=(z[4]+z[3])-g[2]*z[5];common.s[5]=z[5]+z[4];common.s[6]=(z[6]+z[5])-g[3]*z[7];common.s[7]=z[7]+z[6];
 for(unsigned j=1;j<8;j++)if(!(fabs(common.s[j])<=c->c.cap[j]))return 0;
 unsigned mask=0;
 for(unsigned bit=0;bit<2;bit++){
  int y=bit?1:-1;double d=base-(double)y;if(!(fabs(d)<=c->c.cap[0]))continue;
  uint32_t hist=((p->hist<<1)|bit)&PMASK;if(position+depth>=27&&(pop(hist)<4||pop(hist)>24))continue;
  double e=y-v,cost=p->cost+e*e+c->dcpen*d*d;if(cost>cutoff)continue;
  r[bit].cost=cost;r[bit].hist=hist;r[bit].s=common;r[bit].s.s[0]=d;
  double lower=project_rank(c,p,r+bit,depth,e,cost);
  if(!(lower<=cutoff))continue;
  mask|=1u<<bit;
 }
 if(!mask)return 0;
 double scaled[8],sq[8],row[8];for(unsigned j=1;j<8;j++){scaled[j]=c->c.a[j]*common.s[j];row[j]=c->L[0][j]*scaled[j];}
 
#ifdef BEAM_LOW
 for(unsigned j=1;j<8&&j<c->active_rows;j++){double a=0.;for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*scaled[k];sq[j]=a*a;}for(unsigned j=c->active_rows;j<8;j++)sq[j]=0.;
#else
 for(unsigned j=1;j<8;j++){double a=0.;for(unsigned k=j;k<8;k++)a=a+c->L[j][k]*scaled[k];sq[j]=a*a;}
#endif
 for(unsigned bit=0;bit<2;bit++)if(mask&(1u<<bit)){
  double d=r[bit].s.s[0],a=0.;a=a+c->L[0][0]*(c->c.a[0]*d);for(unsigned k=1;k<8;k++)a=a+row[k];double en=0.;en=en+a*a;for(unsigned k=1;k<8;k++)en=en+sq[k];
  double rank=r[bit].cost+c->term*en;
  rank=rank+c->pw_h*r[bit].se*r[bit].se;rank=rank+c->pw_c*r[bit].ce*r[bit].ce;rank=rank+c->tw_h*r[bit].te*r[bit].te;rank=rank+c->tw_c*r[bit].ct*r[bit].ct;
  if(!isfinite(rank)||rank>cutoff){mask&=~(1u<<bit);continue;}
  r[bit].rank=rank;r[bit].bits[0]=p->bits[0];r[bit].bits[1]=p->bits[1];setbit(r[bit].bits,depth,bit);
 }
 return mask;
}
#endif
#ifdef BEAM_DIVERSE
/* Diversity-first frontier: one best rank per recent output-history bin,
 * then fill spare capacity with the best remaining candidates. This is a
 * new controller, not a behavior-preserving optimization. */
static void diverse_select(const beam_cfg *c,const path *pool,unsigned used,unsigned *idx,unsigned *nb){
 unsigned groups[32],mask=(1u<<c->diversity_bits)-1,limit=mask+1;
 for(unsigned j=0;j<limit;j++)groups[j]=UINT32_MAX;
 for(unsigned j=0;j<used;j++){unsigned g=pool[j].hist&mask;if(groups[g]==UINT32_MAX||precedes(pool+j,pool+groups[g]))groups[g]=j;}
 *nb=0;for(unsigned j=0;j<limit;j++)if(groups[j]!=UINT32_MAX)insert_index(pool,idx,nb,c->width,groups[j]);
 if(*nb<c->width){unsigned first=*nb,rest[WMAX],nr=0;for(unsigned j=0;j<used;j++){int seen=0;for(unsigned k=0;k<first;k++)if(idx[k]==j)seen=1;if(!seen)insert_index(pool,rest,&nr,c->width-first,j);}for(unsigned j=0;j<nr;j++)idx[(*nb)++]=rest[j];
 /* Reestablish global deterministic rank ordering for next expansion. */
 for(unsigned j=1;j<*nb;j++){unsigned k=j,v=idx[j];while(k&&precedes(pool+v,pool+idx[k-1])){idx[k]=idx[k-1];k--;}idx[k]=v;}}
}
#endif
static int __attribute__((unused)) plan_index(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth
#ifdef BEAM_DEFERRED
 ,uint64_t *deferred_visits,unsigned *peak_deferred
#endif
 ) {
 path storage[2][2*(WMAX+1)+1],pin={.s=s->s,.hist=s->hist},candidate;unsigned index[2][WMAX+1]={{0}},side=0,n=1;int pinned=s->retain_n!=0;storage[0][0]=pin;

#ifdef BEAM_DEFERRED
 /* One deferred legal prefix per depth, only after the pinned suffix.
  * This is one bounded search, with no output commitment until a complete
  * plan exists. All branches use the same objective, width and bounds.
  * The stack is transient, so committed-state continuation is unchanged. */
 path deferred[HMAX];unsigned char available[HMAX]={0};unsigned visits=0;
 uint64_t initial_nodes=*nodes,limit=4ull*c->h*(2ull*(c->width+1)+1);
 unsigned k=0;
 while(k<c->h){
  if(*nodes-initial_nodes+2ull*n+(unsigned)(pinned&&k<s->retain_n)>limit){*failed_depth=k;return 0;}
  const unsigned selection=c->width+(k>=s->retain_n&&k+1<c->h);
#else
#ifndef BEAM_DIVERSE
 const unsigned selection=c->width;
#endif
 for(unsigned k=0;k<c->h;k++){
#endif
  path *a=storage[side],*b=storage[side^1];unsigned *ia=index[side],*ib=index[side^1];unsigned nb=0,used=0;
#ifdef BEAM_VECTOR
  for(unsigned i=0;i<n;i+=LANES){const path *pp[LANES];unsigned m=n-i<LANES?n-i:LANES;for(unsigned j=0;j<m;j++)pp[j]=a+ia[i+j];*nodes+=2*m;unsigned count=vector_children(c,pp,m,x[k],position,k,b+used,ib,&nb);
#ifndef BEAM_DIVERSE
 for(unsigned j=0;j<count;j++)insert_index(b,ib,&nb,selection,used+j);
#endif
 used+=count;}
#else
  for(unsigned i=0;i<n;i++){path pair[2];*nodes+=2;unsigned mask;
#ifdef BEAM_LAZY
  double cutoff=nb==c->width?b[ib[nb-1]].rank:INFINITY;mask=lazy_pair(c,a+ia[i],x[k],position,k,pair,cutoff);
#else
  mask=child_pair(c,a+ia[i],x[k],position,k,pair);
#endif
  for(unsigned bit=0;bit<2;bit++)if(mask&(1u<<bit)){
#ifdef BEAM_PHASED
 if(phase_check_next(c,k)&&!next_viable(c,pair+bit,x[k+1],position+k+1))continue;
#endif
 b[used]=pair[bit];
#ifndef BEAM_DIVERSE
 insert_index(b,ib,&nb,selection,used);
#endif
 used++;}}
#endif
#ifdef BEAM_DIVERSE
  diverse_select(c,b,used,ib,&nb);
#endif
#ifdef BEAM_GAP
  /* All legal children competed under the complete original rank. Drop
   * ranks outside the declared slack, but retain the minimum frontier
   * whenever available. This is heuristic pruning, not a feasibility proof. */
  if(nb>c->min_width){double cutoff=b[ib[0]].rank+c->rank_slack;while(nb>c->min_width&&b[ib[nb-1]].rank>cutoff)nb--;}
#endif
#ifdef BEAM_DEFERRED
  available[k]=0;
  if(nb>c->width){deferred[k]=b[ib[c->width]];available[k]=1;nb=c->width;}
#endif
  if(pinned&&k<s->retain_n){(*nodes)++;if(child(c,&pin,x[k],position,k,getbit(s->retained,k),&candidate)
#ifdef BEAM_PHASED
 &&(!phase_check_next(c,k)||next_viable(c,&candidate,x[k+1],position+k+1))
#endif
 ){pin=candidate;int seen=0;for(unsigned j=0;j<nb;j++)if(b[ib[j]].bits[0]==pin.bits[0]&&b[ib[j]].bits[1]==pin.bits[1])seen=1;if(!seen){b[used]=pin;ib[nb++]=used;}}else pinned=0;}
  if(!nb){
#ifdef BEAM_DEFERRED
   /* Expand the most recent unvisited deferred prefix. Earlier retained
    * lanes never get replayed or altered. Each chosen branch is consumed. */
   int j=(int)k-1;while(j>=(int)s->retain_n&&!available[j])j--;
   if(j>=(int)s->retain_n&&visits<c->deferred_limit){
    storage[side][0]=deferred[j];index[side][0]=0;n=1;
    memset(available+j,0,sizeof(available)-(size_t)j);k=(unsigned)j+1;
    visits++;(*deferred_visits)++;if(visits>*peak_deferred)*peak_deferred=visits;continue;
   }
#endif
   *failed_depth=k;return 0;
  }n=nb;side^=1;
#ifdef BEAM_DEFERRED
  k++;
#endif
 }
 path *a=storage[side];unsigned *ia=index[side],best=ia[0];for(unsigned j=1;j<n;j++)if(precedes(a+ia[j],a+best))best=ia[j];result[0]=a[best].bits[0];result[1]=a[best].bits[1];return 1;
}
#endif
/* Maintain a pinned retained prefix as a normal search lane, even when the
 * beam's current rank would prune it. Beyond the retained prefix all lanes
 * compete under the same rank; no retry or fallback after failure. */
#ifndef BEAM_INDEX
static int plan(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 path a[WMAX+1],b[WMAX+1],pin={.s=s->s,.hist=s->hist},candidate;unsigned n=1;int pinned=s->retain_n!=0;a[0]=pin;
 for(unsigned k=0;k<c->h;k++){
  unsigned nb=0;
#ifdef BEAM_FAST
  for(unsigned i=0;i<n;i++){path pair[2];*nodes+=2;unsigned mask=child_pair(c,a+i,x[k],position,k,pair);for(unsigned bit=0;bit<2;bit++)if(mask&(1u<<bit))insert(b,&nb,c->width,pair+bit);}
#else
  for(unsigned i=0;i<n;i++)for(unsigned bit=0;bit<2;bit++){(*nodes)++;if(child(c,a+i,x[k],position,k,bit,&candidate))insert(b,&nb,c->width,&candidate);}
#endif
  if(pinned&&k<s->retain_n){(*nodes)++;if(child(c,&pin,x[k],position,k,getbit(s->retained,k),&candidate)){pin=candidate;int seen=0;for(unsigned j=0;j<nb;j++)if(b[j].bits[0]==pin.bits[0]&&b[j].bits[1]==pin.bits[1])seen=1;if(!seen)b[nb++]=pin;}else pinned=0;}
  if(!nb){*failed_depth=k;return 0;}n=nb;memcpy(a,b,n*sizeof(path));
 }
 unsigned best=0;for(unsigned j=1;j<n;j++)if(precedes(a+j,a+best))best=j;result[0]=a[best].bits[0];result[1]=a[best].bits[1];return 1;
}
#else
#define plan plan_index
#endif
#ifdef BEAM_ROLLOUT
/* A distinct controller: fixed ensemble of greedy full trajectories. At each
 * depth, the difference of the two quadratic ranks depends only on row zero
 * of the terminal potential. All other rows are common. Evaluate that
 * difference algebraically; roundoff need not match beam rank comparisons.
 * No beam retry, no recovery after exhaustion. The previous legal prefix is
 * one of the predeclared lanes; remaining lanes always start afresh. */
static int rollout_plan(const beam_cfg *c,const beam_state *s,const double *x,uint64_t position,uint64_t result[2],uint64_t *nodes,unsigned *failed_depth){
 static const double factors[]={1.,1.,.5,2.,.25,4.,.75,1.5,.125,8.,.375,3.,.625,1.25,2.5,5.};
 path best={0};int have=0;unsigned maxdepth=0;
 double k[8];for(unsigned j=0;j<8;j++)k[j]=c->L[0][j]*c->c.a[j];
 for(unsigned lane=0;lane<c->width;lane++){
  path p={.s=s->s,.hist=s->hist};double terminal=c->term*factors[lane%16];unsigned depth;
  for(depth=0;depth<c->h;depth++){
   const double v=qvalue(&c->c,&p.s,x[depth]);if(!(fabs(v)<=c->c.v_cap))break;
   state n=advance(&c->c,&p.s,x[depth],0); /* base before subtracting y */
   int common=1;for(unsigned j=1;j<8;j++)if(!(fabs(n.s[j])<=c->c.cap[j]))common=0;
   if(!common)break;
   const double b=n.s[0], fm=(double)(2*depth+1)-c->h, fc=(double)(2*depth+1)-c->commit;
   uint32_t hist=(p.hist<<1)&PMASK;unsigned ones=pop(hist);
   int legal0=fabs(b+1.)<=c->c.cap[0],legal1=fabs(b-1.)<=c->c.cap[0];
   if(position+depth>=27){legal0=legal0&&ones>=4&&ones<=24;legal1=legal1&&ones+1>=4&&ones+1<=24;}
   *nodes+=2;
   if(!legal0&&!legal1)break;
   unsigned bit;
   if(lane==0&&depth<s->retain_n){bit=getbit(s->retained,depth);if(!(bit?legal1:legal0))break;}
   else if(!legal0||!legal1)bit=(unsigned)legal1;
   else {
    double a=k[0]*b;for(unsigned j=1;j<8;j++)a=a+k[j]*n.s[j];
    double score=v+c->dcpen*b;score=score+(terminal*k[0])*a;
    score=score-c->pw_h*(p.se-v);score=score-(c->tw_h*fm)*(p.te-fm*v);
    if(depth<c->commit){score=score-c->pw_c*(p.ce-v);score=score-(c->tw_c*fc)*(p.ct-fc*v);}
    if(!isfinite(score))break;
    bit=(unsigned)(score>0.);
   }
   const int y=bit?1:-1;const double e=y-v;n.s[0]=b-y;p.s=n;p.hist=hist|bit;
   p.cost=p.cost+e*e+c->dcpen*n.s[0]*n.s[0];p.se=p.se+e;p.te=p.te+e*fm;
   if(depth<c->commit){p.ce=p.ce+e;p.ct=p.ct+e*fc;}
   setbit(p.bits,depth,bit);
  }
  if(depth>maxdepth)maxdepth=depth;
  if(depth!=c->h)continue;
  p.rank=p.cost+c->term*potential(c,&p.s);p.rank=p.rank+c->pw_h*p.se*p.se;p.rank=p.rank+c->pw_c*p.ce*p.ce;p.rank=p.rank+c->tw_h*p.te*p.te;p.rank=p.rank+c->tw_c*p.ct*p.ct;
  if(isfinite(p.rank)&&(!have||precedes(&p,&best))){best=p;have=1;}
 }
 if(!have){*failed_depth=maxdepth;return 0;}result[0]=best.bits[0];result[1]=best.bits[1];return 1;
}
#undef plan
#define plan rollout_plan
#endif
#ifdef BEAM_SOA
#include "beam_soa.h"
#endif
#ifdef BEAM_DISCREPANCY
#include "beam_discrepancy.h"
#endif
#ifdef BEAM_BLEND
#include "beam_blend.h"
#endif
#ifdef BEAM_VIABILITY
#include "r7_viability.h"
#endif
#ifdef BEAM_TEACHER
#include "r7_teacher.h"
#endif
#ifdef BEAM_ENSEMBLE
#include "r7_ensemble.h"
#endif
#ifdef BEAM_BLOCK
#include "beam_block.h"
#endif
#ifdef BEAM_BLOCK_SOA
#include "beam_block_soa.h"
#endif
#ifdef BEAM_FACTOR
#include "r7_factor.h"
#endif
#ifdef BEAM_FACTOR_SOA
#include "r7_factor_soa.h"
#endif
#ifdef BEAM_FACTOR_TOPK
#include "r8_factor_topk.h"
#endif
#ifdef BEAM_R10_LANES
#include "r10_overlap.h"
#endif
#ifdef BEAM_R9_FAST
#include "r9_fast.h"
#endif
#ifdef BEAM_R9_EXCHANGE
#include "r9_exchange.h"
#endif
#ifdef BEAM_R9_BOUNDED
#include "r9_bounded.h"
#endif
#ifdef BEAM_R9_FOUR
#include "r9_four.h"
#endif
#ifdef BEAM_R9_FOURNET
#include "r9_fournet.h"
#endif
#ifdef BEAM_R9_GUARDED
#include "r15_select.h"
#endif
#ifdef BEAM_PERIODIC
#include "r8_periodic.h"
#endif
#ifdef BEAM_R11_PROFILE
/* Diagnostic builds only: invariant TSC ticks, not core-clock cycles.
 * The fences separate the three measured regions. Raw ticks include
 * measurement overhead and may include host descheduling. */
static inline uint64_t r11_tsc(void){_mm_lfence();uint64_t t=__rdtsc();_mm_lfence();return t;}
#endif
#ifndef BEAM_TEST
int main(int argc,char **argv){
 if(argc!=14)die("usage: native-beam config start count output|- state-in|- quarter|- dc hz1 amp1 hz2 amp2 hz3 amp3");
 if(fegetround()!=FE_TONEAREST)die("rounding mode");
#if defined(__SSE2__)
 if(_mm_getcsr()&0xe040u)die("FTZ/DAZ/rounding");
#endif
#ifdef BEAM_R10_STATS
 atexit(r10_stats);
#endif
 beam_cfg c={0};read_beam(&c,argv[1]);
#ifdef BEAM_R10_FIXED
 r10_check_fixed(&c);
#endif
 uint64_t start=num(argv[2]),count=num(argv[3]);if(!count||start%c.commit||count%c.commit||count>UINT64_MAX-start-HMAX)die("sample range");beam_state st={0};
 if(strcmp(argv[5],"-")){FILE *f=fopen(argv[5],"r");if(!f)die("state missing");for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",st.s.s+j)!=1)die("state");if(fscanf(f,"%" SCNu32 " %u %" SCNu64 " %" SCNu64,&st.hist,&st.retain_n,&st.retained[0],&st.retained[1])!=4||st.hist>PMASK||st.retain_n!=c.h-c.commit)die("controller state");char extra;if(fscanf(f," %c",&extra)!=EOF||ferror(f)||fclose(f))die("state tail");}else if(start)die("missing continuation state");if(!legal(&c.c,&st.s))die("initial bounds");
 fixture f={0};f.dc=real(argv[7]);double admission=fabs(f.dc);for(unsigned j=0;j<3;j++){uint64_t hz=num(argv[8+2*j]);if(hz>=RATE/2u)die("hz range");f.hz[j]=(unsigned)hz;f.amp[j]=real(argv[9+2*j]);if(!hz&&f.amp[j]!=0)die("zero frequency amplitude");admission+=fabs(f.amp[j]);}if(admission>.5)die("fixture admission");
 if(f.hz[0]||f.hz[1]||f.hz[2]){FILE *q=fopen(argv[6],"rb");f.quarter=malloc((QTR+1ull)*sizeof(double));if(!q||!f.quarter||fread(f.quarter,sizeof(double),QTR+1ull,q)!=QTR+1ull||fgetc(q)!=EOF||ferror(q)||fclose(q))die("quarter fixture");if(f.quarter[0]!=0||f.quarter[QTR]!=1)die("quarter endpoints");}else if(strcmp(argv[6],"-"))die("unexpected quarter");
 FILE *out=NULL;if(strcmp(argv[4],"-")){out=fopen(argv[4],"wbx");if(!out)die("output exists or unwritable");}uint64_t n=0,nodes=0,peak_nodes=0;int64_t sum=0;double peak[8]={0},vpeak=0,epeak=0;const char *failure=NULL;unsigned failed_depth=0;double wall=timer(CLOCK_MONOTONIC),cpu=timer(CLOCK_PROCESS_CPUTIME_ID);unsigned char pack[8192];size_t used=0;unsigned byte=0;
#ifdef BEAM_DEFERRED
 uint64_t deferred_visits=0;unsigned peak_deferred=0;
#endif
#ifdef BEAM_R11_PROFILE
 uint64_t profile_fixture=0,profile_plan=0,profile_commit=0,profile_windows=0;
#endif
 while(n<count){double x[HMAX];
#ifdef BEAM_R11_PROFILE
  uint64_t tick0=r11_tsc();
#endif
#ifdef BEAM_R9_COMMIT
  /* Exact integer phase advance, initialized from the absolute sample
   * position; avoids repeated modular multiplication per fixture sample. */
  for(unsigned j=0;j<c.h;j++)x[j]=f.dc;
  for(unsigned k=0;k<3;k++)if(f.hz[k]){
   unsigned phase=(unsigned)(((start+n)%RATE)*f.hz[k]%RATE);
   for(unsigned j=0;j<c.h;j++){
    unsigned t=phase%(RATE/2u);double z=f.quarter[t<=QTR?t:RATE/2u-t];if(phase>=RATE/2u)z=-z;
    x[j]=x[j]+f.amp[k]*z;phase+=f.hz[k];if(phase>=RATE)phase-=RATE;
   }
  }
  for(unsigned j=0;j<c.h;j++)if(!(fabs(x[j])<=.5)){failure="input";break;}
#else
  for(unsigned j=0;j<c.h;j++){x[j]=sample(&f,start+n+j);if(!(fabs(x[j])<=.5)){failure="input";break;}}
#endif
  if(failure)break;
#ifdef BEAM_R11_PROFILE
  uint64_t tick1=r11_tsc();
#endif
  uint64_t chosen[2],before=nodes;int planned=plan(&c,&st,x,start+n,chosen,&nodes,&failed_depth
#ifdef BEAM_DEFERRED
 ,&deferred_visits,&peak_deferred
#endif
 );
#ifdef BEAM_R11_PROFILE
 uint64_t tick2=r11_tsc();
#endif
#ifdef BEAM_DEFERRED
 if(nodes-before>peak_nodes)peak_nodes=nodes-before;
 if(!planned){failure="search_exhaustion";break;}
#else
 if(!planned){failure="search_exhaustion";break;}
 if(nodes-before>peak_nodes)peak_nodes=nodes-before;
#endif
#ifdef BEAM_R9_COMMIT
  /* All committed arithmetic uses the reference evaluation order. The
   * eight independent state products and updates share one vector; the
   * quantizer dot-product addition is still ordered from state 0 to 7. */
  __m512d z=_mm512_loadu_pd(st.s.s),pk=_mm512_loadu_pd(peak),aa=_mm512_loadu_pd(c.c.a),caps=_mm512_loadu_pd(c.c.cap);
  const __m512i prev=_mm512_setr_epi64(0,0,1,2,3,4,5,6),next=_mm512_setr_epi64(1,0,3,0,5,0,7,0);
  const __m512d gg=_mm512_setr_pd(c.c.g[0],0.,c.c.g[1],0.,c.c.g[2],0.,c.c.g[3],0.);
  for(unsigned j=0;j<c.commit;j++){
   unsigned bit=getbit(chosen,j);int y=bit?1:-1;double prod[8];_mm512_storeu_pd(prod,_mm512_mul_pd(aa,z));
   double v=x[j];for(unsigned k=0;k<8;k++)v=v+prod[k];
   __m512d r=_mm512_mask_add_pd(z,0xfe,z,_mm512_permutexvar_pd(prev,z));
   r=_mm512_mask_sub_pd(r,0x55,r,_mm512_mul_pd(gg,_mm512_permutexvar_pd(next,z)));
   r=_mm512_mask_add_pd(r,1,r,_mm512_set1_pd(x[j]));r=_mm512_mask_sub_pd(r,1,r,_mm512_set1_pd((double)y));
   __m512d mag=_mm512_andnot_pd(_mm512_set1_pd(-0.),r);
   if(!(fabs(v)<=c.c.v_cap)||_mm512_cmp_pd_mask(mag,caps,_CMP_LE_OQ)!=255)die("internal committed path mismatch");
   z=r;pk=_mm512_max_pd(pk,mag);st.hist=((st.hist<<1)|bit)&PMASK;double a=fabs(v);if(a>vpeak)vpeak=a;a=fabs(y-v);if(a>epeak)epeak=a;sum+=y;
   byte=(byte<<1)|bit;if((n&7)==7){pack[used++]=(unsigned char)byte;byte=0;if(used==sizeof(pack)){if(out&&fwrite(pack,1,used,out)!=used)die("output write");used=0;}}n++;
  }
  _mm512_storeu_pd(st.s.s,z);_mm512_storeu_pd(peak,pk);
#else
  for(unsigned j=0;j<c.commit;j++){unsigned bit=getbit(chosen,j);int y=bit?1:-1;double v=qvalue(&c.c,&st.s,x[j]);state s=advance(&c.c,&st.s,x[j],y);if(!(fabs(v)<=c.c.v_cap)||!legal(&c.c,&s))die("internal committed path mismatch");st.s=s;st.hist=((st.hist<<1)|bit)&PMASK;for(unsigned k=0;k<8;k++){double a=fabs(st.s.s[k]);if(a>peak[k])peak[k]=a;}double a=fabs(v);if(a>vpeak)vpeak=a;a=fabs(y-v);if(a>epeak)epeak=a;sum+=y;byte=(byte<<1)|bit;if((n&7)==7){pack[used++]=(unsigned char)byte;byte=0;if(used==sizeof(pack)){if(out&&fwrite(pack,1,used,out)!=used)die("output write");used=0;}}n++;}
#endif
  st.retain_n=c.h-c.commit;st.retained[0]=st.retained[1]=0;for(unsigned j=0;j<st.retain_n;j++)setbit(st.retained,j,getbit(chosen,j+c.commit));
#ifdef BEAM_R11_PROFILE
  uint64_t tick3=r11_tsc();profile_fixture+=tick1-tick0;profile_plan+=tick2-tick1;profile_commit+=tick3-tick2;profile_windows++;
#endif
 }
#ifdef BEAM_R11_PROFILE
 fprintf(stderr,"{\"fixture_ticks\":%"PRIu64",\"planner_ticks\":%"PRIu64",\"commit_ticks\":%"PRIu64",\"windows\":%"PRIu64"}\n",profile_fixture,profile_plan,profile_commit,profile_windows);
#endif
 if(out&&(fwrite(pack,1,used,out)!=used||fflush(out)||fclose(out)))die("output close");
 cpu=timer(CLOCK_PROCESS_CPUTIME_ID)-cpu;wall=timer(CLOCK_MONOTONIC)-wall;
 printf("{\"start\":%" PRIu64 ",\"requested\":%" PRIu64 ",\"samples\":%" PRIu64 ",\"signed_sum\":%" PRId64 ",\"cpu_s\":%.9g,\"wall_s\":%.9g,\"nodes\":%" PRIu64 ",\"peak_nodes\":%" PRIu64 ",\"v_peak\":%.17g,\"e_peak\":%.17g,\"failure\":",start,count,n,sum,cpu,wall,nodes,peak_nodes,vpeak,epeak);if(failure)printf("\"%s\"",failure);else printf("null");printf(",\"state\":[");for(unsigned j=0;j<8;j++)printf("%s\"%a\"",j?",":"",st.s.s[j]);printf("],\"peak\":[");for(unsigned j=0;j<8;j++)printf("%s%.17g",j?",":"",peak[j]);printf("],\"history\":%" PRIu32 ",\"retain_n\":%u,\"retained\":[%" PRIu64 ",%" PRIu64 "],\"failed_depth\":%u,\"first_failure_sample\":",st.hist,st.retain_n,st.retained[0],st.retained[1],failed_depth);if(failure)printf("%" PRIu64,start+n);else printf("null");
#ifdef BEAM_DEFERRED
 printf(",\"deferred_visits\":%" PRIu64 ",\"peak_deferred\":%u,\"deferred_limit\":%u,\"plan_node_limit\":%" PRIu64,deferred_visits,peak_deferred,c.deferred_limit,(uint64_t)(4ull*c.h*(2ull*(c.width+1)+1)));
#endif
 printf(",\"unpacked_tail_bits\":0}\n");free(f.quarter);return failure?10:0;
}

#endif /* BEAM_TEST */
