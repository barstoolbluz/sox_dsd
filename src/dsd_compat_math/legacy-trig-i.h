/* Deterministic legacy binary64 trigonometry, derived from glibc 2.41
 * sysdeps/ieee754/dbl-64/s_sin.c, s_sincos.c, usncs.h, sincostab.c, branred.c, branred.h.
 * IBM Accurate Mathematical Library, written by International Business
 * Machines Corp. Copyright (C) 1997-2025 Free Software Foundation, Inc.
 * GNU Lesser General Public License, version 2.1 or (at your option) later.
 * Distributed WITHOUT ANY WARRANTY; see https://www.gnu.org/licenses/.
 * Adaptations: fixed-width words, private names, independently
 * reconstructed and pinned table. No runtime libm transcendental calls.
 * Internal routines require nearest-even strict binary64.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <float.h>
#include <fenv.h>
#include "legacy-table.h"
static const double sn3=-1.66666666666664880952546298448555E-01,
  sn5=8.33333214285722277379541354343671E-03,
  cs2=4.99999999999999999999950396842453E-01,
  cs4=-4.16666666666664434524222570944589E-02,
  cs6=1.38888874007937613028114285595617E-03,
  big=0x1.8p45,hp0=0x1.921fb54442d18p0,hp1=0x1.1a62633145c07p-54,
  mp1=0x1.921fb58000000p0,mp2=-0x1.dde973c000000p-27,
  pp3=-0x1.cb3b398000000p-55,pp4=-0x1.d747f23e32ed7p-83,
  hpinv=0x1.45f306dc9c883p-1,toint=0x1.8p52;
static inline uint64_t trig_word(double x){uint64_t b;memcpy(&b,&x,8);return b;}
static inline uint32_t trig_high(double x){return (uint32_t)(trig_word(x)>>32)&UINT32_C(0x7fffffff);}
static inline int trig_supported(double x){return trig_high(x)<UINT32_C(0x7ff00000);}
static inline const double *trig_table(double u){unsigned i=(uint32_t)trig_word(u);if(i>=110)abort();return legacy_table[i];}
static inline double trig_cos(double x,double dx){
  if(x<0)dx=-dx;
  double u=big+fabs(x);x=fabs(x)-(u-big)+dx;
  double xx=x*x,s=x+x*xx*(sn3+xx*sn5),c=xx*(cs2+xx*(cs4+xx*cs6));
  const double *t=trig_table(u);double cor=(t[3]-s*t[1]-t[2]*c)-t[0]*s;
  return t[2]+cor;
}
static inline double trig_sin(double x,double dx){
  if(fabs(x)<0.126){
    const double s1=-0x1.5555555555555p-3,s2=0x1.1111111110ecep-7,
      s3=-0x1.a01a019db08b8p-13,s4=0x1.71de27b9a7ed9p-19,
      s5=-0x1.addffc2fcdf59p-26;
    double xx=x*x,p=((((s5*xx+s4)*xx+s3)*xx+s2)*xx)+s1;
    double t=((p*x-0.5*dx)*xx+dx);return x+t;
  }
  double old=x;if(x<=0)dx=-dx;
  double u=big+fabs(x);x=fabs(x)-(u-big);
  double xx=x*x,s=x+(dx+x*xx*(sn3+xx*sn5)),c=x*dx+xx*(cs2+xx*(cs4+xx*cs6));
  const double *t=trig_table(u);double cor=(t[1]+s*t[3]-t[0]*c)+t[2]*s;
  return copysign(t[0]+cor,old);
}
static inline unsigned trig_reduce_small(double x,double *a,double *da){
  double t=x*hpinv+toint,xn=t-toint,y=(x-xn*mp1)-xn*mp2;
  unsigned n=(unsigned)(trig_word(t)&3u);
  double t1=xn*pp3,t2=y-t1,db=(y-t2)-t1;
  t1=xn*pp4;double b=t2-t1;db+=(t2-b)-t1;
  *a=b;*da=db;return n;
}
/* glibc branred's two 24-bit-base convolutions. The exponent-derived
 * scale is constructed as an exact normal power of two. Keep all
 * compensated sums in the original order. */
static const double trig_two_over_pi[75]={
  10680707.,7228996.,1387004.,2578385.,16069853.,
  12639074.,9804092.,4427841.,16666979.,11263675.,
  12935607.,2387514.,4345298.,14681673.,3074569.,
  13734428.,16653803.,1880361.,10960616.,8533493.,
  3062596.,8710556.,7349940.,6258241.,3772886.,
  3769171.,3798172.,8675211.,12450088.,3874808.,
  9961438.,366607.,15675153.,9132554.,7151469.,
  3571407.,2607881.,12013382.,4155038.,6285869.,
  7677882.,13102053.,15825725.,473591.,9065106.,
  15363067.,6271263.,9264392.,5636912.,4652155.,
  7056368.,13614112.,10155062.,1944035.,9527646.,
  15080200.,6658437.,6231200.,6832269.,16767104.,
  5075751.,3212806.,1398474.,7579849.,6349435.,
  12618859.,4703257.,12806093.,14477321.,2786137.,
  12875403.,9837734.,14528324.,13719321.,343717.};
static inline void trig_reduce_piece(double x,double *b,double *bb,double *sum)
{
  int k=((int)((trig_word(x)>>52)&2047u)-450)/24;
  if(k<0)k=0;
  /* For every finite binary64 after multiplication by 2^-600 and
   * splitting, k is <= 42. This check prevents an out-of-range read
   * even if the arithmetic contract has been violated. */
  if(k>42)abort();
  uint64_t bits=(uint64_t)(1599-24*k)<<52;
  double scale,r[6],s,t=0.;memcpy(&scale,&bits,8);
  *sum=0.;
  for(unsigned i=0;i<6;i++){r[i]=x*trig_two_over_pi[k+i]*scale;scale*=0x1p-24;}
  for(unsigned i=0;i<3;i++){s=(r[i]+toint)-toint;*sum+=s;r[i]-=s;}
  for(unsigned i=0;i<6;i++)t+=r[5-i];
  double q=(((((r[0]-t)+r[1])+r[2])+r[3])+r[4])+r[5];
  s=(t+toint)-toint;*sum+=s;t-=s;
  *b=t+q;*bb=(t-*b)+q;
  s=(*sum+0x1.8p54)-0x1.8p54;*sum-=s;
}
static inline unsigned trig_reduce_large(double x,double *a,double *da)
{
  const double split=0x1.0000002p27,mp2_large=-0x1.dde974p-27;
  double b1,bb1,b2,bb2,sum1,sum2;
  x*=0x1p-600;double t=x*split,x1=t-(t-x),x2=x-x1;
  trig_reduce_piece(x1,&b1,&bb1,&sum1);trig_reduce_piece(x2,&b2,&bb2,&sum2);
  double sum=sum1+sum2,b=b1+b2,bb=fabs(b1)>fabs(b2)?(b1-b)+b2:(b2-b)+b1;
  if(b>0.5){b-=1.;sum+=1.;}else if(b< -0.5){b+=1.;sum-=1.;}
  double s=b+(bb+bb1+bb2);t=((b-s)+bb)+(bb1+bb2);
  b=s*split;double t1=b-(b-s),t2=s-t1;b=s*hp0;
  bb=(((t1*mp1-b)+t1*mp2_large)+t2*mp1)+(t2*mp2_large+s*hp1+t*hp0);
  s=b+bb;t=(b-s)+bb;*a=s;*da=t;
  return (unsigned)(int)sum&3u;
}
static inline unsigned trig_reduce(double x,double *a,double *da)
{return trig_high(x)<UINT32_C(0x419921fb)?trig_reduce_small(x,a,da):trig_reduce_large(x,a,da);}
static inline double trig_nonfinite(double x)
{if(isinf(x))errno=EDOM;return x/x;}
static inline void trig_underflow(double x)
{if(x!=0. && fabs(x)<DBL_MIN){volatile double tiny=x*x;(void)tiny;}}
static inline double trig_reduced(double a,double da,unsigned n){double r=(n&1)?trig_cos(a,da):trig_sin(a,da);return (n&2)?-r:r;}
static inline double compat_sin(double x){
  uint32_t k=trig_high(x);double a,da;
  if(k<0x3e500000){trig_underflow(x);return x;}
  if(k<0x3feb6000)return trig_sin(x,0.);
  if(k<0x400368fd)return copysign(trig_cos(hp0-fabs(x),hp1),x);
  if(!trig_supported(x))return trig_nonfinite(x);
  unsigned n=trig_reduce(x,&a,&da);return trig_reduced(a,da,n);
}
static inline double compat_cos(double x){
  uint32_t k=trig_high(x);double a,da;
  if(k<0x3e400000)return 1.;
  if(k<0x3feb6000)return trig_cos(x,0.);
  if(k<0x400368fd){double y=hp0-fabs(x);a=y+hp1;da=(y-a)+hp1;return trig_sin(a,da);}
  if(!trig_supported(x))return trig_nonfinite(x);
  unsigned n=trig_reduce(x,&a,&da);return trig_reduced(a,da,n+1);
}
static inline void compat_sincos(double x,double *s,double *c){
  uint32_t k=trig_high(x);double a,da;
  if(k<0x3e400000){trig_underflow(x);*s=x;*c=1.;return;}
  if(k<0x3feb6000){*s=trig_sin(x,0.);*c=trig_cos(x,0.);return;}
  if(k<0x400368fd){double y=hp0-fabs(x);a=y+hp1;da=(y-a)+hp1;*s=copysign(trig_cos(a,da),x);*c=trig_sin(a,da);return;}
  if(!trig_supported(x)){*s=*c=trig_nonfinite(x);return;}
  unsigned n=trig_reduce(x,&a,&da);if(n==1||n==2){a=-a;da=-da;}
  if(n&1){double *tmp=s;s=c;c=tmp;}
  *s=trig_sin(a,da);double xx=trig_cos(a,da);*c=(n&2)?-xx:xx;
}
