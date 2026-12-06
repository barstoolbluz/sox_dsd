#ifndef DSD1024_RESEARCH_H
#define DSD1024_RESEARCH_H
#include <stdint.h>
#include <stddef.h>
#define FS UINT64_C(45158400)
/* Research-only state caps from SoX's generic legacy runaway guard. They are
 * not a certified invariant or replacement for P19's candidate-specific caps. */
static const double caps[8]={0x1p10,0x1p12,0x1p15,0x1p18,0x1p21,0x1p24,0x1p27,0x1p30};
typedef struct {double a[8],g[8],bias;uint32_t order;} Config;
typedef struct {
 double s[8], peak[8], vpeak, prev;
 uint64_t frames, ones, excursions, maxrun, run;
 uint32_t hist, histn, pop, minpop, maxpop, status, coord;
} State;
/* state starts zero with minpop=29. Failures are sticky; on rejection no
 * decision, physical state, history, or frame count is committed. The last
 * partial byte is MSB-first with zero padding. Return committed samples. */
size_t encode(const Config*,State*,const double*,size_t,size_t,uint8_t*);
int fp_ok(void);
#endif
