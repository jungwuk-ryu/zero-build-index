#!/bin/bash
# v3 against v2 under the team's R8 protocol (compare/run_experiment.py: new
# process per run, sequential pre-read of the data before every run, 512 MB
# limit, hit/miss order alternating, Q order shuffled per repetition, 10
# repetitions, every answer verified first), in one session.  Order per data
# set: v2 batch, v3 batch, v3 single, v2 single (ABBA, against drift).
#   build/zbi_r8bench     = v3 (include/zbi.hpp)
#   build/v2/zbi_r8bench  = v2 (include/zbi_v2.hpp; the binary of §5.3)
set -e
. "$(dirname "$0")/../bench/env.sh"
Z=$ZBI_ROOT; OUT=$R/r8proto
COUNTS="1 10 100 1000 10000 100000 1000000 10000000 50000000"
for ds in dense sparse; do
  data=$SOSD_DATA/uniform_${ds}_200M_uint32
  src="SOSD gen_uniform.py --uint32 --many$([ $ds = sparse ] && echo ' --sparse' || true), seed 42; sha256 = team file"
  for m in zbi2 zbi3 zbi3_single zbi2_single; do
    case $m in
      zbi2)        bench=$B/v2/zbi_r8bench; envs="ZBI_CALL=batch" ;;
      zbi2_single) bench=$B/v2/zbi_r8bench; envs="ZBI_CALL=single" ;;
      zbi3)        bench=$B/zbi_r8bench;    envs="ZBI_CALL=batch" ;;
      zbi3_single) bench=$B/zbi_r8bench;    envs="ZBI_CALL=single" ;;
    esac
    echo "=== $ds $m $(date +%H:%M:%S)"
    env $envs python3 $Z/compare/run_experiment.py --data $data --out $OUT/v3/$ds-$m --source "$src" \
        --counts $COUNTS --repeats 10 --bench $bench --runner $B/job_runner_linux
    rm -f $OUT/v3/$ds-$m/queries.hit.bin $OUT/v3/$ds-$m/queries.miss.bin   # 300 MB each; hashes kept in query_manifest.json
  done
done
echo R8PROTO_V3_DONE
