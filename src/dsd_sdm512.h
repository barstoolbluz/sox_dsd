/* R15 DSD512: bounded streaming adapter for the frozen 96/96 controller. */
#ifndef LSX_DSD_SDM512_H
#define LSX_DSD_SDM512_H
#include <stddef.h>
#include <stdint.h>
#define LSX_SDM512_CANDIDATE_ID "1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1"
#define LSX_SDM512_BLOCK 96u
enum { LSX_SDM512_OK, LSX_SDM512_ARGUMENT, LSX_SDM512_FP, LSX_SDM512_INPUT,
       LSX_SDM512_EXHAUSTED, LSX_SDM512_INTERNAL };
typedef struct {
  double z[8];
  uint64_t samples;
  uint32_t history;
} lsx_sdm512_state;
typedef int (*lsx_sdm512_plan)(const lsx_sdm512_state *, const double *, uint64_t [2], uint64_t *, unsigned *);
typedef int (*lsx_sdm512_commit)(lsx_sdm512_state *, const double *, const uint64_t [2],size_t,int8_t *);
typedef struct {
  lsx_sdm512_state state;
  lsx_sdm512_plan plan;
  lsx_sdm512_commit commit;
  const char *backend;
  double input[LSX_SDM512_BLOCK];
  int8_t output[LSX_SDM512_BLOCK];
  size_t input_n, output_pos, output_n;
  uint64_t nodes;
  unsigned failed_depth;
  int status, ended;
  int lanes; /* sdm_lanes/planner512.inc plans full blocks */
} lsx_sdm512;
int lsx_sdm512_init(lsx_sdm512 *);
size_t lsx_sdm512_space(const lsx_sdm512 *);
int lsx_sdm512_push(lsx_sdm512 *,const double *,size_t);
/* lsx_sdm512_push(l,x,n) and then lsx_sdm512_push(r,y,n), with a common plan
 * when both blocks fill. The status of each stream is in its own object. */
void lsx_sdm512_push_pair(lsx_sdm512 *l,lsx_sdm512 *r,const double *x,const double *y,size_t n);
int lsx_sdm512_end(lsx_sdm512 *);
int lsx_sdm512_read(lsx_sdm512 *,int8_t *,size_t *);
int lsx_sdm512_done(const lsx_sdm512 *);
static inline const char *lsx_sdm512_status_reason(int s)
{
  switch(s){case LSX_SDM512_OK:return "ok";case LSX_SDM512_ARGUMENT:return "argument or backend unavailable";
  case LSX_SDM512_FP:return "floating-point environment";case LSX_SDM512_INPUT:return "input";
  case LSX_SDM512_EXHAUSTED:return "search_exhaustion";case LSX_SDM512_INTERNAL:return "internal controller invariant";
  default:return "unknown failure";}
}
#endif
