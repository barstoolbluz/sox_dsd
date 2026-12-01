#ifndef BEAM12_COMMIT_BATCH_H
#define BEAM12_COMMIT_BATCH_H
/* Noncontracted, ordered binary64 dot products, one independent sample
 * per lane. Transpose four consecutive state rows, never sum horizontally. */
static inline __m256d dot4(const BeamConfig *p,const double st[5][12],const double *in){
 __m256d v=_mm256_loadu_pd(in);
 for(unsigned k=0;k<12;k+=4){
  __m256d a=_mm256_loadu_pd(st[0]+k),b=_mm256_loadu_pd(st[1]+k),c=_mm256_loadu_pd(st[2]+k),d=_mm256_loadu_pd(st[3]+k);
  __m256d ab0=_mm256_unpacklo_pd(a,b),ab1=_mm256_unpackhi_pd(a,b),cd0=_mm256_unpacklo_pd(c,d),cd1=_mm256_unpackhi_pd(c,d);
  __m256d x0=_mm256_permute2f128_pd(ab0,cd0,0x20),x1=_mm256_permute2f128_pd(ab1,cd1,0x20),x2=_mm256_permute2f128_pd(ab0,cd0,0x31),x3=_mm256_permute2f128_pd(ab1,cd1,0x31);
  v=_mm256_add_pd(v,_mm256_mul_pd(_mm256_set1_pd(p->a[k]),x0));
  v=_mm256_add_pd(v,_mm256_mul_pd(_mm256_set1_pd(p->a[k+1]),x1));
  v=_mm256_add_pd(v,_mm256_mul_pd(_mm256_set1_pd(p->a[k+2]),x2));
  v=_mm256_add_pd(v,_mm256_mul_pd(_mm256_set1_pd(p->a[k+3]),x3));
 }
 return v;
}
/* Preserve the original update order, including signed-zero handling of
 * fmin/fmax, esum, run counters and prefix on failure. */
static inline __attribute__((always_inline)) void commit_one(BeamState *s,const double *t,double v,double e,int q,uint32_t roll,uint32_t pop,int8_t *out){
 s->emax=fmax(s->emax,e);s->qmax=fmax(s->qmax,fabs(v));s->esum+=e*e;s->changed+=(q!=(signbit(v)?-1:1));memcpy(s->s,t,sizeof s->s);
 for(int i=0;i<12;i++)s->maxabs[i]=fmax(s->maxabs[i],fabs(t[i]));
 s->s0min=fmin(s->s0min,t[0]);s->s0max=fmax(s->s0max,t[0]);s->rolling=roll;s->pop=pop;s->sum+=q;s->run=q==s->old?s->run+1:1;s->old=q;if(s->run>s->maxrun)s->maxrun=s->run;s->samples++;*out=(int8_t)q;
}
/* At most 4 speculative recurrence steps; no caller-owned state changes
 * until the corresponding exact dot and legality have been checked. If
 * the recurrence fails, repeat the original scalar path for that block. */
static inline int commit_bits(const BeamConfig *p,BeamState *s,const double *in,int8_t *out,size_t *done,size_t n,uint64_t bits){
 size_t j=0;
 for(;n-j>=4;j+=4){
  double st[5][12],v[4];int q[4];memcpy(st[0],s->s,sizeof s->s);unsigned valid=1;
  for(unsigned k=0;k<4;k++){q[k]=(bits>>(j+k))&1?1:-1;if(!next(p,st[k],in[*done+k],q[k],st[k+1])){valid=0;break;}}
  if(!valid)break;
  _mm256_storeu_pd(v,dot4(p,st,in+*done));
  for(unsigned k=0;k<4;k++){
   double e=fabs(q[k]-v[k]);uint32_t roll,pop;
   if(!(e<=p->elimit)||!population(s->rolling,s->pop,q[k],s->samples,&roll,&pop)){s->status=BEAM_INVARIANT;return s->status;}
   commit_one(s,st[k+1],v[k],e,q[k],roll,pop,out+*done);(*done)++;
  }
 }
 for(;j<n;j++){
  double x=in[*done],v=dot(p->a,s->s,x),t[12];int q=((bits>>j)&1)?1:-1;double e=fabs(q-v);uint32_t roll,pop;
  if(!(e<=p->elimit)||!population(s->rolling,s->pop,q,s->samples,&roll,&pop)||!next(p,s->s,x,q,t)){s->status=BEAM_INVARIANT;return s->status;}
  commit_one(s,t,v,e,q,roll,pop,out+*done);(*done)++;
 }
 return 0;
}
#endif
