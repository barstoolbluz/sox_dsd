/* Eight-state research loop. No recovery, alternate decision, clip, or reset. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <math.h>
#include <float.h>
#include <fenv.h>
#include <errno.h>
#include <time.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif
#if defined(__FAST_MATH__) || FLT_RADIX!=2 || DBL_MANT_DIG!=53 || FLT_EVAL_METHOD!=0
#error strict binary64 required
#endif
#define RATE 22579200u
#define QTR (RATE/4u)
#define MAXH 12u
typedef struct { double a[8],g[4],cap[8],v_cap,terminal; unsigned horizon; } config;
typedef struct { double s[8]; } state;
typedef struct { unsigned hz[3]; double amp[3],dc; double *quarter; } fixture;
static void die(const char *s){fprintf(stderr,"%s\n",s);exit(2);}
static uint64_t num(const char *s){char *e;errno=0;uint64_t v=strtoull(s,&e,10);if(errno||*e||!*s||*s=='-')die("bad integer");return v;}
static double real(const char *s){char *e;errno=0;double v=strtod(s,&e);if(errno||*e||!*s||!isfinite(v))die("bad real");return v;}
static double timer(clockid_t c){struct timespec t;if(clock_gettime(c,&t))die("clock");return t.tv_sec+t.tv_nsec*1e-9;}
static void read_cfg(config *c,const char *path){FILE *f=fopen(path,"r");if(!f)die("config missing");for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",c->a+j)!=1||!isfinite(c->a[j]))die("a");for(unsigned j=0;j<4;j++)if(fscanf(f,"%la",c->g+j)!=1||!isfinite(c->g[j])||c->g[j]<0)die("g");for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",c->cap+j)!=1||!isfinite(c->cap[j])||c->cap[j]<=0)die("cap");if(fscanf(f,"%la %u %la",&c->v_cap,&c->horizon,&c->terminal)!=3||!isfinite(c->v_cap)||c->v_cap<=0||c->horizon<1||c->horizon>MAXH||!isfinite(c->terminal)||c->terminal<0)die("controller");char extra;if(fscanf(f," %c",&extra)!=EOF||ferror(f)||fclose(f))die("config tail");}
static inline double qvalue(const config *c,const state *s,double x){double v=x;for(unsigned j=0;j<8;j++)v=v+c->a[j]*s->s[j];return v;}
static inline state advance(const config *c,const state *s,double x,int y){state n;const double *g=c->g,*z=s->s; n.s[0]=((z[0]-g[0]*z[1])+x)-(double)y;n.s[1]=z[1]+z[0];n.s[2]=(z[2]+z[1])-g[1]*z[3];n.s[3]=z[3]+z[2];n.s[4]=(z[4]+z[3])-g[2]*z[5];n.s[5]=z[5]+z[4];n.s[6]=(z[6]+z[5])-g[3]*z[7];n.s[7]=z[7]+z[6];return n;}
static inline int legal(const config *c,const state *s){for(unsigned j=0;j<8;j++)if(!(fabs(s->s[j])<=c->cap[j]))return 0;return 1;}
static inline double sample(const fixture *f,uint64_t i){double x=f->dc;for(unsigned j=0;j<3;j++)if(f->hz[j]){unsigned k=(unsigned)(((i%RATE)*f->hz[j])%RATE);unsigned t=k%(RATE/2u);double v=f->quarter[t<=QTR?t:RATE/2u-t];if(k>=RATE/2u)v=-v;x=x+f->amp[j]*v;}return x;}
/* An exhaustive receding-horizon controller, commits one bit. Cost is the
 * sum of squared quantizer errors, optional terminal feedback-state energy.
 * A candidate path violating the original bounds is never selected. No
 * widening/retry/quantizer fallback. Greedy is a separate controller ID. */
static void search(const config *c,const state *s,const double *x,unsigned h,unsigned depth,double cost,int first,double *best,int *bit,uint64_t *nodes){
 double v=qvalue(c,s,x[depth]);if(!(fabs(v)<=c->v_cap))return;int preferred=signbit(v)?-1:1;
 for(unsigned j=0;j<2;j++){int y=j?-preferred:preferred;(*nodes)++;state n=advance(c,s,x[depth],y);if(!legal(c,&n))continue;double e=(double)y-v;double z=cost+e*e;if(z>=*best)continue;int q=depth?first:y;
  if(depth+1==h){if(c->terminal>0){for(unsigned k=0;k<8;k++){double a=c->a[k]*n.s[k];z=z+c->terminal*a*a;}}if(z<*best){*best=z;*bit=q;}}
  else search(c,&n,x,h,depth+1,z,q,best,bit,nodes);
 }
}
static int main(int argc,char **argv){
 if(argc!=14)die("usage: native config start count output|- state-in|- quarter|- dc hz1 amp1 hz2 amp2 hz3 amp3");
 if(fegetround()!=FE_TONEAREST)die("rounding mode");
#if defined(__SSE2__)
 if(_mm_getcsr()&0xe040u)die("FTZ/DAZ/rounding");
#endif
 config c;read_cfg(&c,argv[1]);uint64_t start=num(argv[2]),count=num(argv[3]);if(!count||start%8||count%8||count>UINT64_MAX-start-MAXH)die("sample range");state s={{0}};
 if(strcmp(argv[5],"-")){FILE *f=fopen(argv[5],"r");if(!f)die("state missing");for(unsigned j=0;j<8;j++)if(fscanf(f,"%la",s.s+j)!=1)die("state");char extra;if(fscanf(f," %c",&extra)!=EOF||ferror(f)||fclose(f))die("state tail");}else if(start)die("missing continuation state");if(!legal(&c,&s))die("initial bounds");
 fixture f={0};f.dc=real(argv[7]);double admission=fabs(f.dc);for(unsigned j=0;j<3;j++){uint64_t hz=num(argv[8+2*j]);if(hz>=RATE/2u)die("hz range");f.hz[j]=(unsigned)hz;f.amp[j]=real(argv[9+2*j]);if(!hz&&f.amp[j]!=0)die("zero frequency amplitude");admission+=fabs(f.amp[j]);}if(admission>.5)die("fixture admission");
 if(f.hz[0]||f.hz[1]||f.hz[2]){FILE *q=fopen(argv[6],"rb");f.quarter=malloc((QTR+1ull)*sizeof(double));if(!q||!f.quarter||fread(f.quarter,sizeof(double),QTR+1ull,q)!=QTR+1ull||fgetc(q)!=EOF||ferror(q)||fclose(q))die("quarter fixture");if(f.quarter[0]!=0||f.quarter[QTR]!=1)die("quarter endpoints");}else if(strcmp(argv[6],"-"))die("unexpected quarter");
 FILE *out=NULL;if(strcmp(argv[4],"-")){out=fopen(argv[4],"wbx");if(!out)die("output exists or unwritable");}unsigned char pack[8192];size_t used=0;unsigned byte=0;uint64_t nodes=0,peak_nodes=0,n=0;int64_t sum=0;double peak[8]={0},vpeak=0,epeak=0;const char *failure=NULL;double wall=timer(CLOCK_MONOTONIC),cpu=timer(CLOCK_PROCESS_CPUTIME_ID);
 for(;n<count;n++){
  const double x=sample(&f,start+n);if(!(fabs(x)<=.5)){failure="input";break;}
  const double v=qvalue(&c,&s,x);if(!(fabs(v)<=c.v_cap)){failure="quantizer_bound";break;}int y=signbit(v)?-1:1;
  if(c.horizon>1){double input[MAXH];input[0]=x;for(unsigned j=1;j<c.horizon;j++)input[j]=sample(&f,start+n+j);double best=INFINITY;y=0;uint64_t before=nodes;search(&c,&s,input,c.horizon,0,0.,0,&best,&y,&nodes);if(nodes-before>peak_nodes)peak_nodes=nodes-before;if(!y){failure="search_exhaustion";break;}}
  state next=advance(&c,&s,x,y);if(!legal(&c,&next)){failure="state_bound";break;}s=next;
  for(unsigned j=0;j<8;j++){double a=fabs(s.s[j]);if(a>peak[j])peak[j]=a;}double a=fabs(v);if(a>vpeak)vpeak=a;a=fabs(y-v);if(a>epeak)epeak=a;
  sum+=y;byte=(byte<<1)|(y>0);if((n&7)==7){pack[used++]=(unsigned char)byte;byte=0;if(used==sizeof(pack)){if(out&&fwrite(pack,1,used,out)!=used)die("output write");used=0;}}
 }
 if(out){if(fwrite(pack,1,used,out)!=used||fflush(out)||fclose(out))die("output close");}
 cpu=timer(CLOCK_PROCESS_CPUTIME_ID)-cpu;wall=timer(CLOCK_MONOTONIC)-wall;
 printf("{\"start\":%" PRIu64 ",\"requested\":%" PRIu64 ",\"samples\":%" PRIu64 ",\"signed_sum\":%" PRId64 ",\"cpu_s\":%.9g,\"wall_s\":%.9g,\"nodes\":%" PRIu64 ",\"peak_nodes\":%" PRIu64 ",\"v_peak\":%.17g,\"e_peak\":%.17g,\"failure\":",start,count,n,sum,cpu,wall,nodes,peak_nodes,vpeak,epeak);
 if(failure)printf("\"%s\"",failure);else printf("null");printf(",\"state\":[");for(unsigned j=0;j<8;j++)printf("%s\"%a\"",j?",":"",s.s[j]);printf("],\"peak\":[");for(unsigned j=0;j<8;j++)printf("%s%.17g",j?",":"",peak[j]);printf("],\"first_failure_sample\":");if(failure)printf("%" PRIu64,start+n);else printf("null");printf(",\"unpacked_tail_bits\":%u}\n",(unsigned)(n%8));free(f.quarter);return failure?10:0;
}
