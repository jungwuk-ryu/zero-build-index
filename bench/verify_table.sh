#!/bin/bash
# Tier-4 (fine radix table) correctness on skewed files: every uint32 value,
# with the table forced early (declared query count) as batches and as single
# calls, plus the online trigger (no declaration) one call at a time.
. "$(dirname "$0")/env.sh"; A=$ZBI_ADV
export ZBI_NOPACK=1  # exercise the original table kernels
run() { local cpu=$1 out=$2; shift 2; for f in "$@"; do
  ZBI_EXPECT=1000000000000 pin $cpu $B/verify $A/$f exhaustive >> $R/$out 2>/dev/null; echo "exit=$? (batch, ZBI_EXPECT)" >> $R/$out
  ZBI_SINGLE=1 ZBI_EXPECT=1000000000000 pin $cpu $B/verify $A/$f exhaustive >> $R/$out 2>/dev/null; echo "exit=$? (single, ZBI_EXPECT)" >> $R/$out
  ZBI_SINGLE=1 pin $cpu $B/verify $A/$f exhaustive >> $R/$out 2>/dev/null; echo "exit=$? (single, online)" >> $R/$out
done; }
: > $R/verify_table_0.txt; : > $R/verify_table_1.txt; : > $R/verify_table_2.txt; : > $R/verify_table_3.txt
run 0 verify_table_0.txt clusters_10M alldup_1M &
run 1 verify_table_1.txt exponential_10M dense_small_1000 &
run 2 verify_table_2.txt lognormal_10M pair_2 single_1 &
run 3 verify_table_3.txt outlier_10M staircase_10M &
wait
echo VERIFY_TABLE_DONE
