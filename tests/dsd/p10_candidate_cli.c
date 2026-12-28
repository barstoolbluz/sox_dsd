/* Qualification driver ONLY. Not installed and no production
 * environment/CLI override exists. Its sole purpose is exercising the real
 * CLI graph before a profile can be considered for promotion. It defines the
 * two entry points that p10_pcmdsd_production.c renames in its copy of the
 * production pcmdsd.c. */
#include "pcmdsd.h"
#include <stdio.h>
#include <stdlib.h>
int lsx_pcmdsd_qualified(uint32_t hz)
{ return lsx_pcmdsd_profile_find(hz)!=NULL; }
int lsx_pcmdsd_start(sox_effect_t *effect)
{ return lsx_pcmdsd_candidate_start(effect); }

/* The pcmdsd effect handler is defined in libsox (dsd.c). With a static
 * libsox, or a shared one whose reference this program interposes (ELF),
 * its start function is the one above. A shared libsox that binds its own
 * definition (Mach-O two-level namespace) would silently run the production
 * entry point: refuse to run instead. */
const sox_effect_handler_t *lsx_pcmdsd_effect_fn(void);
#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
static void p10_candidate_check(void)
{
  if (lsx_pcmdsd_effect_fn()->start != lsx_pcmdsd_start) {
    fputs("sox_p10_candidate: the pcmdsd effect does not reach the candidate "
          "entry point (shared libsox without interposition); build with a "
          "static libsox\n", stderr);
    exit(2);
  }
}
#endif
