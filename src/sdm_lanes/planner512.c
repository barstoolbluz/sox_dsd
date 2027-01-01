/* The look-ahead form of the R15 planner, for one or two channels. The
 * reference sources supply the configuration and the exact slow selection. */
#define BEAM_TEST
#include "../sdm512/reference/beam.c"
#include "../dsd_sdm512.h"
#include "../sdm512/config-data.h"
#include "planner512.inc"
