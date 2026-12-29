/* OI-ENC-01: exercise the exact production predictive admission function,
 * using a real R15 library context. Injection is at the native-sample
 * boundary, so an earlier source/FIR check cannot mask this defect. */
#include "../../src/pcmdsd.c"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr,"OI-ENC-01 line %d: %s\n",__LINE__,#x); return 1; \
} } while (0)

static int check_bad(double bad, lsx_pcmdsd_failure failure)
{
  lsx_pcmdsd *p=NULL;
  double first[96]={0}, next[8]={0};
  int8_t bits[96];
  size_t n=sizeof(bits);
  lsx_pcmdsd_report r;
  sox_dsd_status_t rc;
  CHECK(lsx_pcmdsd_create(44100,22579200,1.,3,&p)==SOX_DSD_OK && p);
  CHECK(lsx_pcmdsd_profile_of(p)->sdm512_r15);
  CHECK(predictive_accept(p,first,96)==SOX_DSD_OK);
  CHECK(!lsx_sdm512_read(&p->sdm512,bits,&n) && n==96);
  CHECK(predictive_accept(p,first,1)==SOX_DSD_OK);
  next[3]=bad;
  rc=predictive_accept(p,next,8);
  CHECK(lsx_pcmdsd_report_get(p,&r)==SOX_DSD_OK);
  if (rc!=SOX_DSD_NUMERIC_ERROR || r.failure!=failure ||
      r.first_bad_frame!=100 || p->native_received!=97) {
    fprintf(stderr,"admission: rc=%d failure=%d bad-frame=%" PRIu64
        " received=%" PRIu64 "\n",rc,r.failure,r.first_bad_frame,p->native_received);
    lsx_pcmdsd_destroy(p);
    return 1;
  }
  CHECK(r.channel==3);
  CHECK(isnan(bad)?isnan(r.failure_value):r.failure_value==bad);
  CHECK(p->sdm512.input_n==1); /* rejected batch never reaches controller */
  lsx_pcmdsd_destroy(p);
  return 0;
}

int main(void)
{
  int failed=0;
  if (sox_init()!=SOX_SUCCESS) return 2;
  failed+=check_bad(NAN,LSX_PCMDSD_INPUT_NONFINITE);
  failed+=check_bad(INFINITY,LSX_PCMDSD_INPUT_NONFINITE);
  failed+=check_bad(-INFINITY,LSX_PCMDSD_INPUT_NONFINITE);
  failed+=check_bad(nextafter(.5,INFINITY),LSX_PCMDSD_INTERPOLATION_OVERLOAD);
  failed+=check_bad(nextafter(-.5,-INFINITY),LSX_PCMDSD_INTERPOLATION_OVERLOAD);
  printf("OI-ENC-01: %d/5 native admission cases pass\n",5-failed);
  sox_quit();
  return failed!=0;
}
