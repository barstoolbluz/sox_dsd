/* Keep the public ABI unchanged. The dispatcher and scalar backend are
 * compiled without AVX; high-ISA objects are entered only after OS-aware
 * CPU feature checks. The backend is a performance choice, not a fallback
 * after a search failure. */
#include "beam12.h"
#define PROC_ARGS const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done
#define CALL p,s,in,available,commit,out,done
extern int beam12_scalar_process(PROC_ARGS);
#ifdef BEAM12_X86_BACKENDS
extern int beam12_avx2_process(PROC_ARGS);
extern int beam12_avx512_process(PROC_ARGS);
extern int beam12_triangular_process(PROC_ARGS);
extern int beam12_fma_process(PROC_ARGS);
#endif
const char *beam12_backend(void){
#ifdef BEAM12_X86_BACKENDS
 if(__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx512f")&&__builtin_cpu_supports("avx512dq")&&__builtin_cpu_supports("avx512vl")&&__builtin_cpu_supports("fma")&&__builtin_cpu_supports("popcnt"))return "avx512-certified-fma-r8";
 if(__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx512f")&&__builtin_cpu_supports("avx512dq")&&__builtin_cpu_supports("avx512vl"))return "avx512-packed-r3";
 if(__builtin_cpu_supports("avx2"))return "avx2-r2";
#endif
 return "scalar-r1";
}
int beam12_process(PROC_ARGS){
#ifdef BEAM12_X86_BACKENDS
 if(__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx512f")&&__builtin_cpu_supports("avx512dq")&&__builtin_cpu_supports("avx512vl")&&__builtin_cpu_supports("fma")&&__builtin_cpu_supports("popcnt"))return beam12_fma_process(CALL);
 if(__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx512f")&&__builtin_cpu_supports("avx512dq")&&__builtin_cpu_supports("avx512vl"))return beam12_avx512_process(CALL);
 if(__builtin_cpu_supports("avx2"))return beam12_avx2_process(CALL);
#endif
 return beam12_scalar_process(CALL);
}
#ifdef BEAM12_X86_BACKENDS
extern int beam12_plan_process(PROC_ARGS,unsigned workers);
extern int beam12_r9_gather_process(PROC_ARGS);
#endif
/* Explicit R9 opt-in: zero workers selects exact gather; one to three
 * enables speculation. Unsupported ISA uses the inherited dispatcher. */
_Thread_local unsigned beam12_actual_workers;
int beam12_process_speculative(PROC_ARGS,unsigned workers){
 beam12_actual_workers=0;
 if(workers>3)return BEAM_ARGUMENT;
#ifdef BEAM12_X86_BACKENDS
 if(__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx512f")&&__builtin_cpu_supports("avx512dq")&&__builtin_cpu_supports("avx512vl")&&__builtin_cpu_supports("fma")&&__builtin_cpu_supports("popcnt"))return workers?beam12_plan_process(CALL,workers):beam12_r9_gather_process(CALL);
#endif
 return beam12_process(CALL);
}
const char *beam12_speculative_backend(void){
#ifdef BEAM12_X86_BACKENDS
 if(__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx512f")&&__builtin_cpu_supports("avx512dq")&&__builtin_cpu_supports("avx512vl")&&__builtin_cpu_supports("fma")&&__builtin_cpu_supports("popcnt"))return "avx512-certified-fma-r11-fused-refine-speculative";
#endif
 return beam12_backend();
}
