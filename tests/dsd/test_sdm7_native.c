/* Native adapter qualification. Link the actual SoX convenience objects. */
#define _POSIX_C_SOURCE 200809L
#include "dsd_sdm7.h"
#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); exit(1); } } while (0)
static void encode(const double *x,size_t n,unsigned workers,int irregular,int8_t *y,sdm7_state *s,sdm7_stats *r)
{
    lsx_sdm7_stream *p=NULL;
    const size_t chunks[]={1,63,97,4093,128,32769};
    size_t pos=0,got=0,k=0;
    CHECK(!lsx_sdm7_stream_create(workers,0,1,&p));
    while(pos<n) {
        size_t a=irregular?chunks[k++%6]:n-pos;
        if(a>n-pos)a=n-pos;
        CHECK(!lsx_sdm7_stream_push(p,x+pos,&a));pos+=a;
        size_t b=n-got;
        if(irregular && b>257)b=257;
        CHECK(!lsx_sdm7_stream_read(p,y+got,&b));got+=b;
        CHECK(a || b);
    }
    CHECK(!lsx_sdm7_stream_end(p));CHECK(!lsx_sdm7_stream_end(p));
    while(!lsx_sdm7_stream_done(p)) {
        size_t b=n-got;CHECK(b);
        if(irregular && b>511)b=511;
        CHECK(!lsx_sdm7_stream_read(p,y+got,&b));got+=b;CHECK(b);
    }
    CHECK(got==n);lsx_sdm7_stream_state(p,s,r);CHECK(r->samples==n);
    for(size_t i=0;i<n;++i)CHECK(y[i]==1 || y[i]==-1);
    unsigned lo,hi;uint64_t calls;lsx_sdm7_stream_workers(p,&lo,&hi,&calls);
    fprintf(stderr,"%s workers=%u actual=%u..%u calls=%llu samples=%zu\n",lsx_sdm7_stream_backend(p),workers,lo,hi,(unsigned long long)calls,n);
    lsx_sdm7_stream_destroy(p);
}
static void reject(unsigned workers,int mode,unsigned mxcsr)
{
    double x[128]={0};int8_t y[128];lsx_sdm7_stream *p=NULL;
    CHECK(!lsx_sdm7_stream_create(workers,0,1,&p));
    size_t n=128;CHECK(!lsx_sdm7_stream_push(p,x,&n)&&n==128);CHECK(!lsx_sdm7_stream_end(p));
    CHECK(!fesetround(mode));
#if defined(__x86_64__) || defined(__i386__)
    if(mxcsr)_mm_setcsr((_mm_getcsr()&~0xe040u)|mxcsr);
#else
    (void)mxcsr;
#endif
    n=128;CHECK(lsx_sdm7_stream_read(p,y,&n)!=0 && !n);
    CHECK(!fesetround(FE_TONEAREST));
#if defined(__x86_64__) || defined(__i386__)
    _mm_setcsr(_mm_getcsr()&~0xe040u);
#endif
    n=128;CHECK(lsx_sdm7_stream_read(p,y,&n)!=0 && !n);
    sdm7_stats r={0};lsx_sdm7_stream_state(p,NULL,&r);CHECK(!r.samples);
    lsx_sdm7_stream_destroy(p);
}
int main(int argc,char **argv)
{
    CHECK(!fesetround(FE_TONEAREST));
    if(argc==2 && !strcmp(argv[1],"--self-test")) {
        for(unsigned w=0;w<4;++w) {
            reject(w,FE_DOWNWARD,0);reject(w,FE_UPWARD,0);reject(w,FE_TOWARDZERO,0);
#if defined(__x86_64__) || defined(__i386__)
            reject(w,FE_TONEAREST,0x2000);reject(w,FE_TONEAREST,0x4000);reject(w,FE_TONEAREST,0x6000);
            reject(w,FE_TONEAREST,0x0040);reject(w,FE_TONEAREST,0x8000);
#endif
        }
        for(size_t n=1;n<=129;++n) {
            double x[129];int8_t a[129],b[129];sdm7_state sa={0},sb={0};sdm7_stats ra={0},rb={0};
            for(size_t i=0;i<n;++i)x[i]=.25*sin((double)i*.017);
            encode(x,n,0,0,a,&sa,&ra);encode(x,n,3,1,b,&sb,&rb);
            CHECK(!memcmp(a,b,n)&&!memcmp(&sa,&sb,sizeof sa)&&!memcmp(&ra,&rb,sizeof ra));
        }
        puts("PASS: FP rejection, partial sample counts and chunk invariance");return 0;
    }
    CHECK(argc==5);FILE *f=fopen(argv[1],"rb");CHECK(f);CHECK(!fseek(f,0,SEEK_END));long len=ftell(f);CHECK(len>0 && len%sizeof(double)==0);rewind(f);
    size_t n=(size_t)len/sizeof(double);double *x=malloc((size_t)len);int8_t *y=malloc(n);CHECK(x&&y);CHECK(fread(x,sizeof *x,n,f)==n);CHECK(!fclose(f));
    unsigned w=(unsigned)strtoul(argv[3],NULL,10);CHECK(w<=3);sdm7_state s={0};sdm7_stats r={0};
    encode(x,n,w,atoi(argv[4]),y,&s,&r);
    f=fopen(argv[2],"wb");CHECK(f);CHECK(fwrite(y,1,n,f)==n);CHECK(fwrite(&s,sizeof s,1,f)==1);CHECK(fwrite(&r,sizeof r,1,f)==1);CHECK(!fclose(f));free(x);free(y);return 0;
}
