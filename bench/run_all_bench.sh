#!/bin/bash
# Final measurement chain on a quiet machine (about 50 minutes):
#   1. bench/run_bench.py           ZBI vs BS vs RS (batch + single), then the ablation
#   2. compare/run_r8proto.sh       team R8 protocol: R8, CRR, ZBI, bs0 (10 runs, Q up to 50M)
#   3. bench/cold_bench.sh          supplementary cold page cache runs (drops the cache; last)
# Earlier result files are moved to results/old_<time>/ first.
set -u
. "$(dirname "$0")/env.sh"
Z=$ZBI_ROOT; T=$(date +%H%M%S)
mkdir -p $R/old_$T
for f in bench_raw.csv bench_raw_scrub.csv summary.md summary_scrub.md fig_total_vs_q.png fig_speedup_vs_q.png \
         fig_total_vs_q_scrub.png fig_speedup_vs_q_scrub.png bench_run.log bench_run_scrub.log ablation_run.log \
         r8proto r8proto_run.log bench_cold.csv cold_run.log; do
  [ -e $R/$f ] && mv $R/$f $R/old_$T/
done
echo "=== bench $(date +%H:%M:%S)"
python3 $Z/bench/run_bench.py > $R/bench_run.log 2>&1
echo "=== ablation $(date +%H:%M:%S)"
python3 $Z/bench/run_bench.py ablation > $R/ablation_run.log 2>&1
python3 $Z/bench/summarize.py > /dev/null 2>&1
echo "=== r8proto $(date +%H:%M:%S)"
bash $Z/compare/run_r8proto.sh > $R/r8proto_run.log 2>&1
python3 $Z/compare/r8agg.py $R/r8proto > $R/r8proto/summary.md
echo "=== cold $(date +%H:%M:%S)"
bash $Z/bench/cold_bench.sh > $R/cold_run.log 2>&1
for ds in dense sparse; do cat $SOSD_DATA/uniform_${ds}_200M_uint32 > /dev/null; done
echo "BENCH_ALL_DONE $(date +%H:%M:%S)"
