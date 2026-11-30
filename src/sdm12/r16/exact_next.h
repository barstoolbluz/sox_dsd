#ifndef BEAM12_EXACT_NEXT_H
#define BEAM12_EXACT_NEXT_H
/* No contraction or reassociation. All input loads stay in the 12-word
 * arrays. For i=1..10 preserve (d*s+c*prev)-k*next, including k=+0.
 * Coordinate 0 and 11 retain the original scalar operation graph. */
static inline __attribute__((always_inline)) int next(const BeamConfig *p,const double *s,double x,int q,double *t){
 double t0=p->d[0]*s[0]-p->k[0]*s[1];t0=t0+x;t0=t0-(double)q;
 __m512d a=_mm512_mul_pd(_mm512_loadu_pd(p->d+1),_mm512_loadu_pd(s+1));
 __m512d b=_mm512_mul_pd(_mm512_loadu_pd(p->c+1),_mm512_loadu_pd(s));
 __m512d c=_mm512_mul_pd(_mm512_loadu_pd(p->k+1),_mm512_loadu_pd(s+2));
 __m512d u=_mm512_sub_pd(_mm512_add_pd(a,b),c);
 __m128d da=_mm_mul_pd(_mm_loadu_pd(p->d+9),_mm_loadu_pd(s+9));
 __m128d ca=_mm_mul_pd(_mm_loadu_pd(p->c+9),_mm_loadu_pd(s+8));
 __m128d ka=_mm_mul_pd(_mm_loadu_pd(p->k+9),_mm_loadu_pd(s+10));
 __m128d v=_mm_sub_pd(_mm_add_pd(da,ca),ka);
 double t11=p->d[11]*s[11]+p->c[11]*s[10];
 t[0]=t0;_mm512_storeu_pd(t+1,u);_mm_storeu_pd(t+9,v);t[11]=t11;
 if(!(fabs(t0)<=6.))return 0;
 /* Ordered comparisons against DBL_MAX reject NaN and both infinities. */
 __m512d au=_mm512_andnot_pd(_mm512_set1_pd(-0.),u);
 __m128d av=_mm_andnot_pd(_mm_set1_pd(-0.),v);
 return _mm512_cmp_pd_mask(au,_mm512_set1_pd(DBL_MAX),_CMP_LE_OQ)==255 && _mm_cmp_pd_mask(av,_mm_set1_pd(DBL_MAX),_CMP_LE_OQ)==3 && isfinite(t11);
}
#endif
