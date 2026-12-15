#!/bin/bash
# Same-machine comparison under the team's R8 protocol (run_experiment.py):
# new process per run, explicit sequential pre-read of the data file before
# every run, 512,000,000-byte private-memory limit, hit/miss order alternating,
# Q order shuffled per repetition, 10 repetitions, every answer verified first.
# Benches: R8 (team code, Linux harness port), ZBI batch, ZBI single, bs0,
# CRR batch / single (compare/crr.hpp: CRR re-implemented from its report;
# the declared query count Q is given to its build, as CRR's fence policy needs).
set -e
. "$(dirname "$0")/../bench/env.sh"
Z=$ZBI_ROOT; OUT=$R/r8proto
mkdir -p $OUT
COUNTS="1 10 100 1000 10000 100000 1000000 10000000 50000000"
for ds in dense sparse; do
  data=$SOSD_DATA/uniform_${ds}_200M_uint32
  src="SOSD gen_uniform.py --uint32 --many$([ $ds = sparse ] && echo ' --sparse' || true), seed 42; sha256 = team file"
  for m in r8 zbi zbi_single crr crr_single bs0; do
    case $m in
      r8)         bench=$B/r8_bench_linux; envs="" ;;
      zbi)        bench=$B/zbi_r8bench;    envs="ZBI_CALL=batch" ;;
      zbi_single) bench=$B/zbi_r8bench;    envs="ZBI_CALL=single" ;;
      bs0)        bench=$B/zbi_r8bench;    envs="ZBI_METHOD=bs0" ;;
      crr)        bench=$B/zbi_r8bench;    envs="ZBI_METHOD=crr ZBI_CALL=batch" ;;
      crr_single) bench=$B/zbi_r8bench;    envs="ZBI_METHOD=crr ZBI_CALL=single" ;;
    esac
    echo "=== $ds $m $(date +%H:%M:%S)"
    env $envs python3 $Z/compare/run_experiment.py --data $data --out $OUT/$ds-$m --source "$src" \
        --counts $COUNTS --repeats 10 --bench $bench --runner $B/job_runner_linux
    rm -f $OUT/$ds-$m/queries.hit.bin $OUT/$ds-$m/queries.miss.bin   # 300 MB each; hashes kept in query_manifest.json
  done
done
echo R8PROTO_DONE
