#!/bin/bash
# The table's single-query comparison kernel is chosen at run time (cpuid):
# AVX-512F on this VM.  Most laptops run the AVX2 or the SSE2 kernel instead,
# so force each of them (ZBI_SIMD=1 / 0) and check every uint32 value, one
# call at a time with the table forced early (declared query count), on the
# SOSD sparse file and on the skewed and tiny files.  (Batches always use the
# SSE2 kernel, covered by verify_final.sh and verify_table.sh.)
. "$(dirname "$0")/env.sh"; A=$ZBI_ADV
export ZBI_NOPACK=1  # exercise the original table kernels
S=$SOSD_DATA/uniform_sparse_200M_uint32
run() { local cpu=$1 simd=$2 out=$3; shift 3; for f in "$@"; do
  ZBI_SIMD=$simd ZBI_SINGLE=1 ZBI_EXPECT=1000000000000 pin $cpu $B/verify $f exhaustive >> $R/$out 2>/dev/null
  echo "exit=$? (single, ZBI_EXPECT, ZBI_SIMD=$simd, $(basename $f))" >> $R/$out
done; }
: > $R/verify_simd_0.txt; : > $R/verify_simd_1.txt; : > $R/verify_simd_2.txt; : > $R/verify_simd_3.txt
run 0 1 verify_simd_0.txt $S $A/clusters_10M $A/alldup_1M &
run 1 0 verify_simd_1.txt $S $A/clusters_10M $A/alldup_1M &
run 2 1 verify_simd_2.txt $A/exponential_10M $A/lognormal_10M $A/outlier_10M $A/staircase_10M $A/dense_small_1000 $A/pair_2 $A/single_1 &
run 3 0 verify_simd_3.txt $A/exponential_10M $A/lognormal_10M $A/outlier_10M $A/staircase_10M $A/dense_small_1000 $A/pair_2 $A/single_1 &
wait
echo VERIFY_SIMD_DONE
