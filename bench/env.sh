# Common paths for the shell scripts (sourced, not run).  Every value can be
# overridden from the environment, e.g.  SOSD_DATA=/data/sosd bash bench/verify_final.sh
#   ZBI_ROOT      repository root (default: the parent of this folder)
#   SOSD_DATA     folder holding uniform_{dense,sparse}_200M_uint32 (tools/gen_sosd_uniform.py)
#   ZBI_ADV       skewed test files      (tools/gen_adversarial.py)
#   ZBI_ADV_CERT  certificate test files (tools/gen_cert_adversarial.py)
#   ZBI_QUERIES   query files of bench/run_bench.py (build/gen_queries)
#   ZBI_R8Q       query files of compare/run_r8pair_v3.py (zbi_r8bench gen)
#   B, R          build and results folders
export ZBI_ROOT=${ZBI_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
export SOSD_DATA=${SOSD_DATA:-$ZBI_ROOT/data}
export ZBI_ADV=${ZBI_ADV:-$SOSD_DATA/adv}
export ZBI_ADV_CERT=${ZBI_ADV_CERT:-$SOSD_DATA/adv_cert}
export ZBI_QUERIES=${ZBI_QUERIES:-$ZBI_ROOT/work/queries}
export ZBI_R8Q=${ZBI_R8Q:-$ZBI_ROOT/work/r8q}
export B=${B:-$ZBI_ROOT/build} R=${R:-$ZBI_ROOT/results}
# pin CPU COMMAND...: run on one CPU with taskset when it exists and that CPU
# is online (the measurements were made that way); otherwise run unpinned.
pin() { local c=$1; shift
  if command -v taskset >/dev/null 2>&1 && taskset -c "$c" true 2>/dev/null; then taskset -c "$c" "$@"; else "$@"; fi; }
