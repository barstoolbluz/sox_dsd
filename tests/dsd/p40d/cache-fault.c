#include "sox_i.h"
#include <errno.h>
static unsigned checks,seen,fail_at;
#define C(x) do{++checks;if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);return 3;}}while(0)
void *__real_realloc(void*,size_t);
void *__wrap_realloc(void*p,size_t n){if(fail_at&&++seen==fail_at){errno=ENOMEM;return NULL;}return __real_realloc(p,n);}
static void fixture(double *x,size_t n)
{for(size_t i=0;i<n;i++)x[i]=((int)(i%29)-14)*.03125;}
int main(void){
 double a[64],b[64],large[1024],ref[1024];
 for(unsigned f=1;f<=3;f++){
  C(sox_init()==SOX_SUCCESS);
  fixture(a,64);C(lsx_safe_rdft_checked(64,1,a));
  fixture(large,1024);seen=0;fail_at=f;
  C(!lsx_safe_rdft_checked(1024,1,large)&&seen==f);
  fail_at=0;
  fixture(b,64);C(lsx_safe_rdft_checked(64,1,b));C(!memcmp(a,b,sizeof a));
  fixture(large,1024);C(lsx_safe_rdft_checked(1024,1,large));
  fixture(ref,1024);C(lsx_safe_rdft_checked(1024,1,ref));C(!memcmp(large,ref,sizeof large));
  C(sox_quit()==SOX_SUCCESS);
  printf("PASS warm cache growth refusal %u, original transform exact, retry successful\n",f);
 }
 for(unsigned f=1;f<=3;f++){
  C(sox_init()==SOX_SUCCESS);fixture(large,1024);seen=0;fail_at=f;
  C(!lsx_safe_rdft_checked(1024,1,large)&&seen==f);fail_at=0;
  fixture(large,1024);C(lsx_safe_rdft_checked(1024,1,large));
  C(!memcmp(large,ref,sizeof large));C(sox_quit()==SOX_SUCCESS);
  printf("PASS cold cache growth refusal %u then exact retry\n",f);
 }
 printf("PASS %u assertions\n",checks);return 0;
}
