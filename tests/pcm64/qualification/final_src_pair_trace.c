/* Test-only observation of the mono decoder's paired final SRC. Never
 * substitute samples: the CLI's normal continued output remains selected. */
#define _GNU_SOURCE
#include "rate_internal.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lsx_rate_f64_t *subject;
static FILE *inputs, *outputs;
static void bind(lsx_rate_f64_t *ctx)
{
  if (subject && subject != ctx) abort();
  if (!subject) {
    subject = ctx;
    inputs = fopen(getenv("PHASE08_PAIR_INPUT"), "wb");
    outputs = fopen(getenv("PHASE08_PAIR_OUTPUT"), "wb");
    if (!inputs || !outputs) abort();
  }
}
static void record(FILE *f, const lsx_rate_pair *p, size_t n)
{
  if (fwrite(p, sizeof(*p), n, f) != n || fflush(f)) abort();
}
sox_dsd_status_t lsx_rate_f64_process_pair(lsx_rate_f64_t *ctx,
    const lsx_rate_pair *in, size_t *ni, lsx_rate_pair *out, size_t *no)
{
  static sox_dsd_status_t (*real)(lsx_rate_f64_t *, const lsx_rate_pair *,
      size_t *, lsx_rate_pair *, size_t *);
  if (!real) {
    void *sym = dlsym(RTLD_NEXT, "lsx_rate_f64_process_pair");
    memcpy(&real, &sym, sizeof(real));
    if (!real) abort();
  }
  bind(ctx);
  sox_dsd_status_t rc = real(ctx, in, ni, out, no);
  record(inputs, in, *ni);
  record(outputs, out, *no);
  return rc;
}
sox_dsd_status_t lsx_rate_f64_finish_pair(lsx_rate_f64_t *ctx,
    uint64_t target, lsx_rate_pair *out, size_t *no)
{
  static sox_dsd_status_t (*real)(lsx_rate_f64_t *, uint64_t,
      lsx_rate_pair *, size_t *);
  if (!real) {
    void *sym = dlsym(RTLD_NEXT, "lsx_rate_f64_finish_pair");
    memcpy(&real, &sym, sizeof(real));
    if (!real) abort();
  }
  bind(ctx);
  sox_dsd_status_t rc = real(ctx, target, out, no);
  record(outputs, out, *no);
  return rc;
}
