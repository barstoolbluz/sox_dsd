#!/bin/bash
# Isolated diagnostic only. No candidate math is joined into SoX.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); D=$(realpath "$3"); A=$(realpath "$4"); O=$(realpath "$5")
test "$(git hash-object "$A/src/binary64/atan2/atan2.c")" = f65c55edc79ffd730f4001bd168041fe32802557
test "$(git hash-object "$A/src/binary64/atan2/tint.h")" = 60d07af46c466c2de3e5c098124fa52995965c2a
(cd "$D"; while read -r hash path; do test "$(git hash-object "$path")" = "$hash"; done < evidence/pinned-git-blobs.txt)
# Restore the exact existing historical exp/log representation correction in
# disposable storage. No replacement upstream source or source join.
(cd "$O"; git apply --include='src/coremath/phase/*' "$D/evidence/w2-phase-exp-log.patch")
cd "$S"
C=(-DHAVE_CONFIG_H -I"$B" -I"$S/src" -O2 -g -fopenmp -ffp-contract=off -fno-fast-math -fno-lto -fexcess-precision=standard -frounding-math -fno-unsafe-math-optimizations -fno-finite-math-only -fsigned-zeros -ftrapping-math)
gcc "${C[@]}" -c "$A/src/binary64/atan2/atan2.c" -o "$O/atan2.o"
for f in exp log; do gcc "${C[@]}" -c "$O/src/coremath/phase/$f-private.c" -o "$O/$f.o"; done
python - "$S/src/effects_i_dsp.c" "$O" <<'PY'
import pathlib,sys
s=pathlib.Path(sys.argv[1]).read_text();d=pathlib.Path(sys.argv[2])
anchor='static double safe_log(double x)'
assert s.count(anchor)==1
s=s.replace(anchor,'''extern double cr_atan2(double,double);
extern double dsd_phase_exp(double);
extern double dsd_phase_log(double);
static unsigned long long angle_calls,angle_differences;
static double phase_angle(double y,double x)
{
  double host=atan2(y,x), exact=cr_atan2(y,x);
  ++angle_calls;
  if(memcmp(&host,&exact,sizeof(host))) ++angle_differences;
#ifdef P58_PINNED_ATAN2
  return exact;
#else
  return host;
#endif
}
static void phase_trace(const double *words,size_t n)
{
  const char *path=getenv("P58_BRANCH_TRACE");
  if (!path) abort();
  FILE *f=fopen(path,"ab");if(!f)abort();
  if(fwrite(words,sizeof(*words),n,f)!=n || fclose(f))abort();
}
__attribute__((destructor)) static void angle_report(void)
{
  fprintf(stderr,"P58 phase atan2 calls=%llu word differences=%llu\\n",angle_calls,angle_differences);
}
'''+anchor)
for a,b in [
 ('double angle = atan2(work[i + 1], work[i]);','double angle = phase_angle(work[i + 1], work[i]);'),
 ('work[i + 1] = 0;\n  }\n  LSX_PACK(work, work_len);','work[i + 1] = 0;\n  }\n  phase_trace(pi_wraps,(work_len+2)/2);\n  LSX_PACK(work, work_len);')]:
    assert s.count(a)==1,a;s=s.replace(a,b)
(d/"host.c").write_text(s)
# Same phase-local call sites as historical prototype; no other libm remap.
for a,b in [('return log(x);','return dsd_phase_log(x);'),
            ('work[0] = exp(work[0]), work[1] = exp(work[1]);','work[0] = dsd_phase_exp(work[0]), work[1] = dsd_phase_exp(work[1]);'),
            ('double x = exp(work[i]);','double x = dsd_phase_exp(work[i]);')]:
    assert s.count(a)==1,a;s=s.replace(a,b)
(d/"exp-log.c").write_text(s)
PY
for variant in host exp-log full; do
  v=$variant;flags=()
  if [[ $variant == full ]]; then v=exp-log;flags=(-DP58_PINNED_ATAN2); fi
  gcc "${C[@]}" "${flags[@]}" -ffunction-sections -fdata-sections -c "$O/$v.c" -o "$O/$variant.o"
  gcc "${C[@]}" "$D/tools/phase_grid_range.c" "$O/$variant.o" "$O/"{atan2,exp,log}.o "$B/libsox_ng.a" -Wl,--gc-sections -Wl,-l:libFLAC.so.14 -Wl,-l:libpng16.so.16 -lz -lm -lpthread -fopenmp -o "$O/$variant"
  P58_BRANCH_TRACE="$O/$variant.wraps" "$O/$variant" > "$O/$variant.grid" 2> "$O/$variant.log"
done
cmp "$O/exp-log.wraps" "$O/full.wraps"
cmp "$O/exp-log.grid" "$O/full.grid"
