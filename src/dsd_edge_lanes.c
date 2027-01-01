/* See dsd_edge_lanes.h. Compiled for AVX-512F with contraction off. */
#include "dsd_edge_lanes.h"
#include "dsd_kernels.h"
#include <immintrin.h>
#include <sched.h>
#include <string.h>
typedef __m512d V;
#define ADD _mm512_add_pd
#define SUB _mm512_sub_pd
#define MUL _mm512_mul_pd
#define LOADU _mm512_loadu_pd
#define STOREU _mm512_storeu_pd
#define INLINE static inline __attribute__((always_inline))

INLINE void quick_two_sum(V a,V b,V *hi,V *lo)
{
  const V s=ADD(a,b);
  *lo=SUB(b,SUB(s,a));*hi=s;
}
INLINE void two_sum(V a,V b,V *hi,V *lo)
{
  const V s=ADD(a,b),v=SUB(s,a);
  *lo=ADD(SUB(a,SUB(s,v)),SUB(b,v));*hi=s;
}
INLINE void dd_add(V xh,V xl,V yh,V yl,V *rh,V *rl)
{
  V sh,sl,th,tl;
  two_sum(xh,yh,&sh,&sl);two_sum(xl,yl,&th,&tl);
  sl=ADD(sl,th);quick_two_sum(sh,sl,&sh,&sl);
  sl=ADD(sl,tl);quick_two_sum(sh,sl,rh,rl);
}
INLINE void dd_mul(V xh,V xl,V yh,V yl,V *rh,V *rl)
{
  const V p=MUL(xh,yh);
  quick_two_sum(p,ADD(_mm512_fmsub_pd(xh,yh,p),ADD(MUL(xh,yl),MUL(xl,yh))),rh,rl);
}

/* Block sums of sixteen lags: lane sums s[0..3] of lag l in the low half of
 * accumulator l % 4 (+ 4 for l >= 8), lag l + 4 in its high half. */
static void group16(const double *p,const double *q,V e[2],V o[2])
{
  V a0=_mm512_setzero_pd(),a1=a0,a2=a0,a3=a0,b0=a0,b1=a0,b2=a0,b3=a0;
  const __m512i even=_mm512_setr_epi64(0,1,8,9,4,5,12,13),odd=_mm512_setr_epi64(2,3,10,11,6,7,14,15);
  size_t t;
  V u,v;
  for (t=0;t<256;t+=4) {
    const V x=_mm512_broadcast_f64x4(_mm256_loadu_pd(q+t));
    a0=ADD(a0,MUL(LOADU(p+t),x));a1=ADD(a1,MUL(LOADU(p+t+1),x));
    a2=ADD(a2,MUL(LOADU(p+t+2),x));a3=ADD(a3,MUL(LOADU(p+t+3),x));
    b0=ADD(b0,MUL(LOADU(p+t+8),x));b1=ADD(b1,MUL(LOADU(p+t+9),x));
    b2=ADD(b2,MUL(LOADU(p+t+10),x));b3=ADD(b3,MUL(LOADU(p+t+11),x));
  }
  /* s0 + s1 and s2 + s3 */
  u=ADD(_mm512_unpacklo_pd(a0,a1),_mm512_unpackhi_pd(a0,a1));
  v=ADD(_mm512_unpacklo_pd(a2,a3),_mm512_unpackhi_pd(a2,a3));
  e[0]=_mm512_permutex2var_pd(u,even,v);o[0]=_mm512_permutex2var_pd(u,odd,v);
  u=ADD(_mm512_unpacklo_pd(b0,b1),_mm512_unpackhi_pd(b0,b1));
  v=ADD(_mm512_unpacklo_pd(b2,b3),_mm512_unpackhi_pd(b2,b3));
  e[1]=_mm512_permutex2var_pd(u,even,v);o[1]=_mm512_permutex2var_pd(u,odd,v);
}

static void block1(const double *y,size_t i,size_t end,size_t k,double *e,double *o)
{
  double s0=0,s1=0,s2=0,s3=0;
  for (;i+3<end;i+=4) {
    s0+=y[i]*y[i-k];s1+=y[i+1]*y[i+1-k];s2+=y[i+2]*y[i+2-k];s3+=y[i+3]*y[i+3-k];
  }
  for (;i<end;++i) s0+=y[i]*y[i-k];
  *e=s0+s1;*o=s2+s3;
}

void lsx_dsd_edge_lanes_autocorr(const double *y,size_t n,unsigned from,unsigned m,
    double *aut,double *autl)
{
  unsigned k0;
  for (k0=from;k0<=m;k0+=16) {
    const unsigned lags=m+1-k0<16?m+1-k0:16;
    const size_t blocks=n>k0?(n-k0+255)/256:0;
    V h[2],l[2],e[2],o[2];
    double th[16],tl[16];
    size_t b;unsigned g;
    for (g=0;g<2;++g) h[g]=l[g]=_mm512_setzero_pd();
    for (b=0;b<blocks;++b) {
      unsigned have=lags;
      if (k0+15+256*(b+1)<=n) group16(y+k0+256*b,y+256*b,e,o);
      else {
        double te[16]={0},to[16]={0};
        unsigned j;
        for (j=0;j<lags;++j) {
          const size_t i=k0+j+256*b;
          if (i>=n) break;
          block1(y,i,n-i>256?i+256:n,k0+j,te+j,to+j);
        }
        have=j; /* the lags after it have no block b */
        for (g=0;g<2;++g) {e[g]=LOADU(te+8*g);o[g]=LOADU(to+8*g);}
      }
      for (g=0;g<2;++g) {
        V sh,sl,rh,rl;
        const __mmask8 keep=(__mmask8)(have>=8*g+8?0xff:have>8*g?(1u<<(have-8*g))-1:0);
        two_sum(e[g],o[g],&sh,&sl);
        dd_add(h[g],l[g],sh,sl,&rh,&rl);
        h[g]=_mm512_mask_mov_pd(h[g],keep,rh);l[g]=_mm512_mask_mov_pd(l[g],keep,rl);
      }
    }
    for (g=0;g<2;++g) {STOREU(th+8*g,h[g]);STOREU(tl+8*g,l[g]);}
    memcpy(aut+k0,th,lags*sizeof(*aut));memcpy(autl+k0,tl,lags*sizeof(*autl));
  }
}

/* x[at], x[at - 1] .. x[at - 7] */
INLINE V down(const double *x,size_t at)
{
  return _mm512_permutexvar_pd(_mm512_setr_epi64(7,6,5,4,3,2,1,0),LOADU(x+at-7));
}
INLINE void put_down(double *x,size_t at,V v)
{
  STOREU(x+at-7,_mm512_permutexvar_pd(_mm512_setr_epi64(7,6,5,4,3,2,1,0),v));
}

unsigned lsx_dsd_edge_lanes_step(double *ch,double *cl,const double *ah,const double *al,
    unsigned i,double rh,double rl,double *qh,double *ql)
{
  const V vh=_mm512_set1_pd(rh),vl=_mm512_set1_pd(rl);
  V ph=_mm512_setzero_pd(),pl=ph,mh,ml,nh,nl;
  unsigned j=0;
#define DOT(ch,cl,j) dd_mul(ch,cl,down(ah,i+1-(j)),down(al,i+1-(j)),&mh,&ml);dd_add(ph,pl,mh,ml,&ph,&pl);
  for (;j+8<=i/2;j+=8) {
    const V lh=LOADU(ch+j),ll=LOADU(cl+j),uh=down(ch,i-1-j),ul=down(cl,i-1-j);
    dd_mul(vh,vl,lh,ll,&mh,&ml);dd_add(uh,ul,mh,ml,&nh,&nl);
    put_down(ch,i-1-j,nh);put_down(cl,i-1-j,nl);
    dd_mul(vh,vl,uh,ul,&mh,&ml);dd_add(lh,ll,mh,ml,&nh,&nl);
    STOREU(ch+j,nh);STOREU(cl+j,nl);
    DOT(nh,nl,j)
  }
  if (i-2*j) {
    /* at most fifteen terms left in the middle, each with its mirror */
    const unsigned left=i-2*j;
    double xh[24]={0},xl[24]={0},yh[24]={0},yl[24]={0};
    unsigned k;
    for (k=0;k<left;++k) {
      xh[k]=ch[j+k];xl[k]=cl[j+k];yh[k]=ch[i-1-j-k];yl[k]=cl[i-1-j-k];
    }
    for (k=0;k<left;k+=8) {
      dd_mul(vh,vl,LOADU(yh+k),LOADU(yl+k),&mh,&ml);
      dd_add(LOADU(xh+k),LOADU(xl+k),mh,ml,&nh,&nl);
      STOREU(xh+k,nh);STOREU(xl+k,nl);
    }
    memcpy(ch+j,xh,left*sizeof(*ch));memcpy(cl+j,xl,left*sizeof(*cl));
  }
  ch[i]=rh;cl[i]=rl;
  for (;j+8<=i+1;j+=8) {DOT(LOADU(ch+j),LOADU(cl+j),j)}
#undef DOT
  dd_add(ph,pl,_mm512_shuffle_f64x2(ph,ph,0x4e),_mm512_shuffle_f64x2(pl,pl,0x4e),&nh,&nl);
  _mm256_storeu_pd(qh,_mm512_castpd512_pd256(nh));_mm256_storeu_pd(ql,_mm512_castpd512_pd256(nl));
  return j;
}

/* Groups of sixteen that hold only samples from before the block, for all
 * windows of a chunk. */
static unsigned known(unsigned m,unsigned chunk) {return (m-(chunk*LSX_DSD_EDGE_CHUNK+LSX_DSD_EDGE_CHUNK-1))/16;}

static void far_sums(const lsx_dsd_edge_share *s,unsigned chunk)
{
  const double *const x0=s->base+chunk*LSX_DSD_EDGE_CHUNK,*const r=s->r;
  double *to=s->state+chunk*LSX_DSD_EDGE_CHUNK*16;
  const unsigned end=16*known(s->m,chunk);
  const V z=_mm512_setzero_pd();
  unsigned k;
#define EACH(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11)
#define DECLARE(d) V a##d=z,b##d=z;
  EACH(DECLARE)
  for (k=0;k<end;k+=16) {
    const V u=LOADU(r+k),v=LOADU(r+k+8);
#define STEP(d) a##d=ADD(a##d,MUL(LOADU(x0+d+k),u));b##d=ADD(b##d,MUL(LOADU(x0+d+k+8),v));
    EACH(STEP)
  }
#define KEEP(d) _mm512_store_pd(to+16*d,a##d);_mm512_store_pd(to+16*d+8,b##d);
  EACH(KEEP)
}

/* One chunk of the current block, if one is left. */
static int take(lsx_dsd_edge_share *s)
{
  unsigned long t=__atomic_load_n(&s->ticket,__ATOMIC_ACQUIRE);
  if ((t&255)>=LSX_DSD_EDGE_CHUNKS) return 0;
  /* Only an unchanged ticket gives a chunk: the block is still open. */
  if (!__atomic_compare_exchange_n(&s->ticket,&t,t+1,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return 1;
  far_sums(s,(unsigned)(t&255));
  __atomic_add_fetch(&s->done,1,__ATOMIC_RELEASE);
  return 1;
}

static void idle(unsigned *turns)
{
  if (++*turns<256) _mm_pause();
  else sched_yield();
}

void lsx_dsd_edge_lanes_help(lsx_dsd_edge_share *s)
{
  unsigned turns=0;
  while (!__atomic_load_n(&s->over,__ATOMIC_ACQUIRE))
    if (take(s)) turns=0;
    else idle(&turns);
}

static double near_sum(const lsx_dsd_edge_share *s,const double *x,unsigned k,const double *from)
{
  const double *r=s->r;
  const unsigned m=s->m;
  V a=_mm512_load_pd(from),b=_mm512_load_pd(from+8);
  __m256d q;
  double t[4];
  for (;k+15<m;k+=16) {
    a=ADD(a,MUL(LOADU(x+k),LOADU(r+k)));
    b=ADD(b,MUL(LOADU(x+k+8),LOADU(r+k+8)));
  }
  q=_mm256_add_pd(_mm256_add_pd(_mm512_castpd512_pd256(a),_mm512_extractf64x4_pd(a,1)),
      _mm256_add_pd(_mm512_castpd512_pd256(b),_mm512_extractf64x4_pd(b,1)));
  _mm256_storeu_pd(t,q);
  for (;k<m;++k) t[0]+=x[k]*r[k];
  return -((t[0]+t[1])+(t[2]+t[3]));
}

size_t lsx_dsd_edge_lanes_extrapolate(lsx_dsd_edge_share *s,double *y,double *out,
    size_t nout,double bound,double *energy)
{
  const unsigned block=LSX_DSD_EDGE_CHUNKS*LSX_DSD_EDGE_CHUNK,m=s->m;
  size_t i=0,done=0;
  double e=*energy;
  for (;i+block<=nout;i+=block) {
    unsigned t,turns=0;
    s->base=y+i;
    __atomic_store_n(&s->done,0,__ATOMIC_RELAXED);
    __atomic_store_n(&s->ticket,(__atomic_load_n(&s->ticket,__ATOMIC_RELAXED)|255)+1,__ATOMIC_RELEASE);
    while (take(s)) {}
    while (__atomic_load_n(&s->done,__ATOMIC_ACQUIRE)<LSX_DSD_EDGE_CHUNKS) idle(&turns);
    for (t=0;t<block;++t) {
      const double v=near_sum(s,y+i+t,16*known(m,t/LSX_DSD_EDGE_CHUNK),s->state+16*t);
      if (!(v<=bound && v>=-bound)) {done=i+t;goto stop;}
      y[m+i+t]=v;out[i+t]=v;e+=v*v;
    }
  }
  done=i+lsx_dsd_edge_extrapolate_avx512(s->r,m,y+i,out+i,nout-i,bound,&e);
  if (done==nout) *energy=e;
stop:
  __atomic_store_n(&s->over,1,__ATOMIC_RELEASE);
  return done;
}
