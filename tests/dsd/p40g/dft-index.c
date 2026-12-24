#include "sox_i.h"
#include "fft4g.h"
static unsigned calls;
double __real_log(double);
double __wrap_log(double x){++calls;return __real_log(x);}
int main(void)
{
  unsigned cases=0;
  for(size_t n=0;n<=1048576;++n){
    size_t expected=3, half=n/2;
    while(half>=4){half/=4;expected=2+(expected-2)*2;}
    if(dft_br_len(n)!=expected)return 2;
    ++cases;
  }
  for(unsigned k=0;k<=31;++k){
    size_t n=(size_t)1<<k, expected=2+((size_t)1<<(k?k-1:0)/2);
    if(dft_br_len(n)!=expected)return 3;
    ++cases;
  }
  printf("cases=%u log calls=%u\n",cases,calls);
  return calls!=0;
}
