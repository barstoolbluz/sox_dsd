/* Exercise the actual internal header order under configured OpenMP.
 * glibc feature macros have to precede omp.h's libc includes. */
#include "sox_i.h"
#ifdef __linux__
#include <sched.h>
#ifndef HAVE_OPENMP
#error This regression requires configured OpenMP
#endif
#ifndef CPU_SETSIZE
#error GNU CPU affinity interface unavailable after sox_i.h
#endif
int main(void)
{
  cpu_set_t mask;
  CPU_ZERO(&mask);
  CPU_SET(0, &mask);
  return !CPU_ISSET(0, &mask);
}
#else
#error This test requires Linux
#endif
