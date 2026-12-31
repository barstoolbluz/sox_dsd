/* Kernels of dsd_cascade.h. The including file defines, for a vector V of L
 * doubles: LOAD, STORE (aligned), LOADU, STOREU, SET1, ADD, SUB, MUL, ZERO,
 * MEET(a,b,h) = h where a and b agree, else 0, bit by bit, NEGATIVE(byte,
 * half) = all ones where a decision is -1, AND, OR and NAME. L is 8, or 4
 * with two vectors to a row. */

/* Decisions are +/-1, so h * (a + b) is +/-2h or a zero, and a zero does not
 * change a sum. With one operand's sign bit replaced by a one, MEET with
 * -2|h| gives that product times the sign of h. The two operands of a pair
 * are an odd number of odd rows apart, so every other odd row is changed. */
static void NAME(bits)(const double *h,const uint8_t *d,size_t m,double *out,double *rows)
{
  const V minus=SET1(-0.),mid=SET1(h[28]);
  V t[14];
  size_t k,done=0;
  unsigned i;
  for (i=0;i<14;++i) t[i]=SET1(i&1?-2.*h[2*i+1]:2.*h[2*i+1]);
  while (done<m) {
    const size_t n=m-done<LSX_DSD_CASCADE_ROWS/2?m-done:LSX_DSD_CASCADE_ROWS/2;
    size_t r;unsigned part;
    /* rows: 0, 2, 4 ..: the center product; 1, 3 ..: signs */
    for (r=28;r<2*n+28;r+=2) for (part=0;part<8/L;++part)
      STORE(rows+8*r+part*L,OR(mid,AND(minus,NEGATIVE(d[r],part))));
    for (r=1;r<2*n+54;r+=2) for (part=0;part<8/L;++part) {
      const V s=NEGATIVE(d[r],part);
      STORE(rows+8*r+part*L,(r&2)?s:OR(s,minus));
    }
#define ROW(u) LOAD(p+8*(u))
#define PAIR(g,i) \
    if ((i)&1) x##g=ADD(x##g,MEET(a,ROW(2*(g)+55-2*(i)),t[i])); \
    else x##g=SUB(x##g,MEET(a,ROW(2*(g)+55-2*(i)),t[i]));
#define ONE(j) {const V a=ROW(2*(j)+1);PAIR(0,j) PAIR(1,(j)-1) PAIR(2,(j)-2) PAIR(3,(j)-3)}
#define EACH(ONE) ONE(3) ONE(4) ONE(5) ONE(6) ONE(7) ONE(8) ONE(9) ONE(10) ONE(11) ONE(12) ONE(13)
#define KERNEL \
      V x0=CENTER(28),x1=CENTER(30),x2=CENTER(32),x3=CENTER(34); \
      {const V a=ROW(1);PAIR(0,0)} \
      {const V a=ROW(3);PAIR(0,1) PAIR(1,0)} \
      {const V a=ROW(5);PAIR(0,2) PAIR(1,1) PAIR(2,0)} \
      EACH(ONE) \
      {const V a=ROW(29);PAIR(1,13) PAIR(2,12) PAIR(3,11)} \
      {const V a=ROW(31);PAIR(2,13) PAIR(3,12)} \
      {const V a=ROW(33);PAIR(3,13)} \
      STORE(q,x0);STORE(q+8,x1);STORE(q+16,x2);STORE(q+24,x3);
#define CENTER(u) ROW(u)
    for (part=0;part<8/L;++part) for (k=0;k<n;k+=4) {
      const double *p=rows+16*k+part*L;
      double *q=out+8*k+part*L;
      KERNEL
    }
#undef CENTER
#undef PAIR
    done+=n;d+=2*n;out+=8*n;
  }
}

static void NAME(half)(const double *h,const double *in,size_t m,double *out)
{
  const V mid=SET1(h[28]);
  V t[14];
  size_t k;
  unsigned i,part;
  for (i=0;i<14;++i) t[i]=SET1(h[2*i+1]);
#define CENTER(u) MUL(mid,ROW(u))
#define PAIR(g,i) x##g=ADD(x##g,MUL(t[i],ADD(a,ROW(2*(g)+55-2*(i)))));
  for (part=0;part<8/L;++part) for (k=0;k<m;k+=4) {
    const double *p=in+16*k+part*L;
    double *q=out+8*k+part*L;
    KERNEL
  }
#undef CENTER
#undef PAIR
#undef KERNEL
#undef EACH
#undef ONE
#undef ROW
}

/* The one-window kernels add whole groups of SUMS pairs into SUMS partial
 * sums, those to the center product, then the remaining pairs. One sum: the
 * pairs go to the center product directly. AT(g,i) is input i of window g.
 * GROUP windows run together. */
#define WINDOWS(SUMS,GROUP) { \
    V s[GROUP][SUMS],y[GROUP]; \
    unsigned g,l,i=0; \
    for (g=0;g<GROUP;++g) { \
      y[g]=MUL(SET1(h[mid]),AT(g,mid)); \
      for (l=0;l<SUMS;++l) s[g][l]=ZERO; \
    } \
    if (SUMS>1) { \
      for (;i+SUMS<=mid;i+=SUMS) for (l=0;l<SUMS;++l) { \
        const V c=SET1(h[i+l]); \
        for (g=0;g<GROUP;++g) s[g][l]=ADD(s[g][l],MUL(c,ADD(AT(g,i+l),AT(g,taps-1-i-l)))); \
      } \
      for (l=0;l<SUMS;++l) for (g=0;g<GROUP;++g) y[g]=ADD(y[g],s[g][l]); \
    } \
    for (;i<mid;++i) { \
      const V c=SET1(h[i]); \
      for (g=0;g<GROUP;++g) y[g]=ADD(y[g],MUL(c,ADD(AT(g,i),AT(g,taps-1-i)))); \
    } \
    for (g=0;g<GROUP;++g) PUT(g,y[g]); \
  }

static void NAME(last)(const double *h,unsigned taps,unsigned sums,const double *in,size_t m,double *out)
{
  const unsigned mid=taps/2;
  size_t k;
  unsigned part;
#define AT(g,i) LOAD(p+16*(g)+8*(size_t)(i))
#define PUT(g,v) STORE(q+8*(g),v)
#define RUN(SUMS,GROUP) for (part=0;part<8/L;++part) for (k=0;k<m;k+=GROUP) { \
    const double *p=in+16*k+part*L; \
    double *q=out+8*k+part*L; \
    WINDOWS(SUMS,GROUP) }
  if (sums==1) RUN(1,4)
  else if (sums==2) RUN(2,4)
  else if (sums==4) RUN(4,2)
  else RUN(8,1)
#undef RUN
#undef AT
#undef PUT
}

static size_t NAME(line)(const double *h,unsigned taps,unsigned sums,const double *e,const double *o,
    size_t m,double *out)
{
  const unsigned mid=taps/2;
  size_t k=0;
#define AT(g,i) LOADU(((i)&1?o:e)+k+L*(g)+(i)/2)
#define PUT(g,v) STOREU(out+k+L*(g),v)
#define RUN(SUMS,GROUP) \
  for (;k+L*GROUP<=m;k+=L*GROUP) WINDOWS(SUMS,GROUP) \
  for (;k+L<=m;k+=L) WINDOWS(SUMS,1)
  if (sums==1) {RUN(1,4)}
  else if (sums==2) {RUN(2,4)}
  else if (sums==4) {RUN(4,2)}
  else for (;k+L<=m;k+=L) WINDOWS(8,1)
#undef RUN
#undef AT
#undef PUT
  return k;
}
#undef WINDOWS

const lsx_dsd_cascade_kernels NAME(table)={NAME(bits),NAME(half),NAME(last),NAME(line)};
