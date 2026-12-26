/* The production pcmdsd.c for the P10 qualification CLI (sox_p10_candidate),
 * with its two entry points renamed so that p10_candidate_cli.c can define
 * them. Where a static libsox is built the candidate links it statically:
 * these objects come before the archive, so the archive's own pcmdsd object
 * is never needed, and the effect handler in dsd.c reaches the candidate's
 * lsx_pcmdsd_start. Unlike the GNU linker's --wrap, this works with any
 * linker (Apple's included). A shared-only libsox needs symbol interposition
 * for that; p10_candidate_cli.c checks it at startup. The sdm functions it
 * calls come from a private copy of sdm.c (p10_sdm_private.c). */
#define lsx_pcmdsd_qualified lsx_pcmdsd_qualified_production
#define lsx_pcmdsd_start lsx_pcmdsd_start_production
#include "p10_sdm_private.h" /* the sdm functions it calls: the private copy */
#include "pcmdsd.c"
