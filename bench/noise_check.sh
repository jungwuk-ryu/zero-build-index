#!/bin/bash
# Does the per-run CPU-cache scrub (1 GB allocate/touch/free) perturb the next run?
# Alternates runs with and without the scrub; prints total ms per run.
. "$(dirname "$0")/env.sh"
S=$B/scrub; D=$SOSD_DATA; Q=$ZBI_QUERIES; B=$B/bench
for i in $(seq 1 ${1:-15}); do
  for s in scrub none; do
    [ $s = scrub ] && $S
    t=$($B zbi $D/uniform_dense_200M_uint32 $Q/q_dense_1000.bin single 0 --cpu 1 | cut -d, -f7)
    echo "$s $t"
  done
done | awk '{v[$1]=v[$1]" "sprintf("%.2f",$2/1000)} END{for(k in v) print k":"v[k]}'
