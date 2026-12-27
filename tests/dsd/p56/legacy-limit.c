/* A boundary-counter fixture, not a 24-hour DSP run. The actual effect,
 * scheduler and temporary file are used; only the prior input count is seeded. */
#include "sox_i.h"
#include "pcmdsd.h"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#define C(x) do { if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;} } while (0)
#define SECONDS (UINT64_C(24)*3600)
static int one(uint32_t hz,uint64_t length,int scan,int limited)
{
  sox_effect_t e={0};lsx_pcmdsd_private p={0};
  sox_sample_t in[2]={0},out[512];
  size_t n,m;
  int fd=-1,rc,ok=1;
  struct stat before={0},after={0};
  e.priv=&p;e.flows=1;e.in_signal.rate=hz;e.in_signal.channels=1;e.in_signal.length=length;
  p.options.rate_hz=2822400;p.options.reference=LSX_DSD_REF_PCM;
  p.options.encode=LSX_DSD_ENCODE_MASTERING;p.options.clip=LSX_DSD_CLIP_ERROR;
  p.options.headroom=scan?LSX_DSD_HEADROOM_AUTO:LSX_DSD_HEADROOM_NONE;
  C(lsx_pcmdsd_start(&e)==SOX_SUCCESS);
  if(scan){C(p.scan_file);fd=fileno(p.scan_file);C(fd>=0);}
  /* A block ending exactly at the boundary is legal. */
  p.scan_frames=SECONDS*hz-1;
  n=1;m=512;rc=lsx_pcmdsd_flow(&e,in,out,&n,&m);
  C(rc==SOX_SUCCESS && n==1);
  if(limited && p.scan_frames!=SECONDS*hz)ok=0;
  if(scan){C(!fflush(p.scan_file) && !fstat(fd,&before));}
  /* Test both crossing within a block and at an exhausted boundary. */
  p.scan_frames=SECONDS*hz-1;
  n=2;m=512;rc=lsx_pcmdsd_flow(&e,in,out,&n,&m);
  printf("rate=%u length=%llu auto=%d limited=%d crossing=%d in=%zu out=%zu\n",
      hz,(unsigned long long)length,scan,limited,rc,n,m);
  ok &= limited?rc==LSX_EFF_FATAL && !n && !m:rc==SOX_SUCCESS && n==2;
  if(limited && rc==LSX_EFF_FATAL){
    C(p.scan_frames==SECONDS*hz-1);
    if(scan){C(!fflush(p.scan_file) && !fstat(fd,&after));C(before.st_size==after.st_size);}
    n=1;m=512;C(lsx_pcmdsd_flow(&e,in,out,&n,&m)==LSX_EFF_FATAL && !n && !m);
    m=512;C(lsx_pcmdsd_drain(&e,out,&m)==LSX_EFF_FATAL && !m);
  }
  C(lsx_pcmdsd_stop(&e)==SOX_SUCCESS && !p.encoder && !p.scan_file);
  if(scan){errno=0;C(fcntl(fd,F_GETFD)==-1 && errno==EBADF);}
  return !ok;
}
int main(void)
{
  int rc=0;
  for(int scan=0;scan<2;++scan){
    rc|=one(48001,SOX_UNKNOWN_LEN,scan,1);
    rc|=one(UINT32_MAX,SOX_UNKNOWN_LEN,scan,1);
    rc|=one(48001,SOX_UNSPEC,scan,1);
    rc|=one(48001,SECONDS*48001+100,scan,0);
    const uint32_t family[]={11025,22050,44100,88200,176400,352800,705600,
        12000,24000,48000,96000,192000,384000,768000};
    for(size_t i=0;i<array_length(family);++i)
      rc|=one(family[i],SOX_UNKNOWN_LEN,scan,0);
  }
  return rc;
}
