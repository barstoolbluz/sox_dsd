#ifndef BEAM12_SPECULATIVE_H
#define BEAM12_SPECULATIVE_H
#include "beam12.h"
/* Experimental, opt-in. workers=0 selects R9 exact gather (unchanged) on supported AVX-512, 1..3 allows
 * that many dedicated speculative workers per channel. R10 may resume a verified partial plan. Synchronous call;
 * caller buffers must remain valid/immutable until return. No worker may
 * survive return. No change to BeamConfig, BeamState or baseline ABI.
 * Invalid worker counts return BEAM_ARGUMENT without touching buffers.
 * Small calls and insufficient affinity use serial R9 gather. Unsupported
 * CPUs use the inherited serial backend.
 * Timing and FP exception flags are not part of the output/state contract. */
int beam12_process_speculative(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *,unsigned workers);
const char *beam12_speculative_backend(void);
#endif
