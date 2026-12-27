/* Exercise a real configured pthread donor route, without OpenMP.
 * Local-only topology fixture: use one representative per permitted CPU
 * where sysfs is absent. Never use this as physical topology evidence. */
#define _GNU_SOURCE
#include "dsd_sdm7.h"
#include "dsd_sdm12.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <sched.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(2); } } while (0)
static int fixture;
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *path,const char *mode)
{
    unsigned cpu; int n=0;
    if (fixture && sscanf(path,"/sys/devices/system/cpu/cpu%u/topology/thread_siblings_list%n",&cpu,&n)==1 && n>0 && !path[n]) {
        FILE *f=tmpfile(); CHECK(f);
        CHECK(fprintf(f,"%u\n",cpu)>0); rewind(f); return f;
    }
    return __real_fopen(path,mode);
}
enum { N=65536+113 };
static double x[N];
static int8_t y[N];
static void run7(void)
{
    lsx_sdm7_stream *p=NULL;
    size_t consumed=0, emitted=0; unsigned lo,hi; uint64_t calls;
    CHECK(!lsx_sdm7_stream_create(3,0,1,&p));
    while(consumed<N) {
        size_t a=N-consumed,b=N-emitted;
        CHECK(!lsx_sdm7_stream_push(p,x+consumed,&a)); consumed+=a;
        CHECK(!lsx_sdm7_stream_read(p,y+emitted,&b)); emitted+=b;
        CHECK(a||b);
    }
    CHECK(!lsx_sdm7_stream_end(p));
    while(!lsx_sdm7_stream_done(p)) {
        size_t b=N-emitted;
        CHECK(!lsx_sdm7_stream_read(p,y+emitted,&b)); emitted+=b;
        CHECK(b||lsx_sdm7_stream_done(p));
    }
    CHECK(emitted==N);
    lsx_sdm7_stream_workers(p,&lo,&hi,&calls);
    printf("SDM7 backend=%s workers=%u..%u calls=%"PRIu64" decisions=%zu\n",lsx_sdm7_stream_backend(p),lo,hi,calls,emitted);
    lsx_sdm7_stream_destroy(p);
    CHECK(hi>0 && calls>=2);
}
static void run12(void)
{
    lsx_sdm12_stream *p=NULL;
    size_t consumed=0, emitted=0; unsigned lo,hi; uint64_t calls;
    CHECK(!lsx_sdm12_stream_create(LSX_SDM12_CONTROLLER,3,0,1,0,&p));
    while(consumed<N) {
        size_t a=N-consumed,b=N-emitted;
        CHECK(!lsx_sdm12_stream_push(p,x+consumed,&a)); consumed+=a;
        CHECK(!lsx_sdm12_stream_read(p,y+emitted,&b)); emitted+=b;
        CHECK(a||b);
    }
    CHECK(!lsx_sdm12_stream_end(p,NULL));
    while(!lsx_sdm12_stream_done(p)) {
        size_t b=N-emitted;
        CHECK(!lsx_sdm12_stream_read(p,y+emitted,&b)); emitted+=b;
        CHECK(b||lsx_sdm12_stream_done(p));
    }
    CHECK(emitted==N);
    lsx_sdm12_stream_workers(p,&lo,&hi,&calls);
    printf("SDM12 backend=%s workers=%u..%u calls=%"PRIu64" decisions=%zu\n",lsx_sdm12_stream_backend(p),lo,hi,calls,emitted);
    lsx_sdm12_stream_destroy(p);
    CHECK(hi>0 && calls>=2);
}
int main(int argc,char **argv)
{
    cpu_set_t before,after;
    CHECK(argc==3);
    fixture=!strcmp(argv[2],"fixture");
    CHECK(fixture||!strcmp(argv[2],"real-topology"));
    CHECK(!sched_getaffinity(0,sizeof before,&before));
    printf("topology=%s\n",fixture?"local fixture (not physical-core proof)":"host sysfs");
    fflush(stdout);
    for(size_t i=0;i<N;++i) x[i]=(double)((int)(i%37)-18)/4096.;
    if(!strcmp(argv[1],"sdm7")) run7();
    else if(!strcmp(argv[1],"sdm12")) run12();
    else CHECK(0);
    CHECK(!sched_getaffinity(0,sizeof after,&after) && CPU_EQUAL(&before,&after));
    for(size_t i=0;i<N;++i) CHECK(y[i]==1||y[i]==-1);
    puts("PASS worker route");
    return 0;
}
