#!/bin/bash
# Supplementary: cold page cache (data file NOT pre-warmed).  Drops the page
# cache before every run, so the baselines read 800 MB from disk at build and
# ZBI's reads go to disk.  Appends CSV rows to results/bench_cold.csv.
. "$(dirname "$0")/env.sh"
D=$SOSD_DATA; Q=$ZBI_QUERIES; OUT=$R/bench_cold.csv; B=$B/bench
[ -f $OUT ] || echo "dataset,rep,method,mode,Q,build_us,present_us,absent_us,total_us,errors,checksum,peak_ws_mb,private_mb" > $OUT
for ds in dense sparse; do
  for q in 1 1000 100000; do
    # keep the (small) query file cached: only the data file should be cold
    for rep in 0 1 2; do
      for m in zbi bs rs; do
        cat $Q/q_${ds}_$q.bin > /dev/null
        sync; echo 1 > /proc/sys/vm/drop_caches
        cat $Q/q_${ds}_$q.bin > /dev/null
        line=$($B $m $D/uniform_${ds}_200M_uint32 $Q/q_${ds}_$q.bin batch 0 --mem-limit 512 --cpu 1)
        echo "$ds,$rep,$line" >> $OUT
        echo "$ds r$rep $line"
      done
    done
  done
done
