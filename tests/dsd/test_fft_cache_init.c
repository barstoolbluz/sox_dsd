/* The sox_dsd_* API before, between and after sox_init()/sox_quit().
 * Regression for the shared FFT cache: its OpenMP locks were initialised
 * only by sox_init() (LLVM libomp faulted on the uninitialised locks), and
 * sox_init() asserted when the API had already built the cache. Every pass
 * must decode the same input to the same binary64 words. */
#include "sox_ng.h"
#include "sox_dsd.h"
#include "dsd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NATIVE 65536u

static int decode(double *out,size_t cap,size_t *emitted)
{
  static sox_sample_t input[NATIVE];
  sox_dsd_decode_options_t opts;
  sox_dsd_decoder_t *ctx=NULL;
  size_t used=0,n=0;
  int steps=0;
  for (size_t i=0;i<NATIVE;i++)
    input[i]=((i/512)&1)?-SOX_SAMPLE_MAX:SOX_SAMPLE_MAX;
  sox_dsd_decode_options_init(&opts);
  opts.native_hz=2822400;opts.output_hz=176400;opts.channels=1;
  if (sox_dsd_decoder_create(&opts,&ctx)!=SOX_DSD_OK) return 1;
  while (used<NATIVE) {
    size_t in=NATIVE-used,room=cap-n;
    sox_dsd_status_t rc;
    if (in>200) in=200;
    rc=sox_dsd_decoder_process(ctx,input+used,&in,out+n,&room);
    if ((rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) ||
        (!in && !room) || ++steps>1000000) return 2;
    used+=in;n+=room;
  }
  for (;;) {
    size_t room=cap-n;
    sox_dsd_status_t rc=sox_dsd_decoder_finish(ctx,out+n,&room);
    if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) return 3;
    n+=room;
    if (rc==SOX_DSD_DONE) break;
    if (!room || ++steps>1000000) return 4;
  }
  sox_dsd_decoder_destroy(ctx);
  *emitted=n;
  return 0;
}

int main(void)
{
  enum {CAP=NATIVE/16+64};
  static double first[CAP],again[CAP];
  size_t n0=0,n=0;
  int pass,rc;
  if ((rc=decode(first,CAP,&n0))) {fprintf(stderr,"before sox_init: %d\n",rc);return 1;}
  if (!n0) {fprintf(stderr,"no output\n");return 1;}
  for (pass=0;pass<4;pass++) {
    /* Pass 0: sox_init() after the API built the cache. Pass 1: inside.
     * Pass 2: after sox_quit() destroyed the locks. Pass 3: inside again. */
    if (pass==0 || pass==3) {
      if (sox_init()!=SOX_SUCCESS) {fprintf(stderr,"sox_init failed\n");return 1;}
    }
    if ((rc=decode(again,CAP,&n))) {fprintf(stderr,"pass %d: %d\n",pass,rc);return 1;}
    if (n!=n0 || memcmp(first,again,n*sizeof(*again))) {
      fprintf(stderr,"pass %d: output differs\n",pass);return 1;
    }
    if (pass==1 || pass==3) sox_quit();
  }
  printf("PASS fft cache: API before/after sox_init and after sox_quit, %zu identical words\n",n0);
  return 0;
}
