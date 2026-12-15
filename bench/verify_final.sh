#!/bin/bash
# Full correctness suite for the final build (~15 min on 4 cores).
#   exhaustive : every uint32 value on both SOSD files and on the certificate test files
#                (cert files and dense again with a declared query count: early certificates),
#                as batches and as single find() calls (ZBI_SINGLE=1)
#   allkeys    : every present key (+-1 neighbours on sparse), positioned-read path only
#                (sparse split in two halves of the scrambled order, one per core)
#   random     : random mixes x {single, batches} x {default, rent only, map only}
. "$(dirname "$0")/env.sh"; D=$SOSD_DATA
( pin 0 $B/verify $D/uniform_sparse_200M_uint32 allkeys 1 0 0 2 > $R/verify_allkeys_sparse_rent.txt 2> $R/verify_allkeys_sparse_rent.log; echo "exit=$?" >> $R/verify_allkeys_sparse_rent.txt
  ZBI_SINGLE=1 pin 0 $B/verify $D/uniform_sparse_200M_uint32 exhaustive > $R/verify_exhaustive_sparse_single.txt 2> $R/verify_exhaustive_sparse_single.log; echo "exit=$?" >> $R/verify_exhaustive_sparse_single.txt ) &
( pin 3 $B/verify $D/uniform_sparse_200M_uint32 allkeys 1 0 1 2 > $R/verify_allkeys_sparse_rent_part2.txt 2> $R/verify_allkeys_sparse_rent_part2.log; echo "exit=$?" >> $R/verify_allkeys_sparse_rent_part2.txt
  : > $R/verify_exhaustive_single.txt
  for f in $D/uniform_dense_200M_uint32 $ZBI_ADV_CERT/*; do
    ZBI_SINGLE=1 pin 3 $B/verify $f exhaustive >> $R/verify_exhaustive_single.txt 2>/dev/null; echo "exit=$?" >> $R/verify_exhaustive_single.txt
    ZBI_SINGLE=1 ZBI_EXPECT=1000000000000 pin 3 $B/verify $f exhaustive >> $R/verify_exhaustive_single.txt 2>/dev/null; echo "exit=$? (ZBI_EXPECT)" >> $R/verify_exhaustive_single.txt
  done ) &
( pin 1 $B/verify $D/uniform_dense_200M_uint32 allkeys 0 0 > $R/verify_allkeys_dense_rent.txt 2> $R/verify_allkeys_dense_rent.log; echo "exit=$?" >> $R/verify_allkeys_dense_rent.txt
  pin 1 $B/verify $D/uniform_sparse_200M_uint32 exhaustive > $R/verify_exhaustive_sparse.txt 2> $R/verify_exhaustive_sparse.log; echo "exit=$?" >> $R/verify_exhaustive_sparse.txt ) &
( pin 2 $B/verify $D/uniform_dense_200M_uint32 exhaustive > $R/verify_exhaustive_dense.txt 2> $R/verify_exhaustive_dense.log; echo "exit=$?" >> $R/verify_exhaustive_dense.txt
  : > $R/verify_exhaustive_cert.txt
  for f in $ZBI_ADV_CERT/*; do pin 2 $B/verify $f exhaustive >> $R/verify_exhaustive_cert.txt 2>/dev/null; echo "exit=$?" >> $R/verify_exhaustive_cert.txt; done
  # the same with a large declared query count: certificates at the first query (expect_queries)
  for f in $ZBI_ADV_CERT/* $D/uniform_dense_200M_uint32; do ZBI_EXPECT=1000000000000 pin 2 $B/verify $f exhaustive >> $R/verify_exhaustive_cert.txt 2>/dev/null; echo "exit=$? (ZBI_EXPECT)" >> $R/verify_exhaustive_cert.txt; done
  for w in sosd adv cert; do pin 2 bash $ZBI_ROOT/bench/verify_all.sh $w > $R/verify_random_$w.log 2>&1; done ) &
wait
# tier 4 (fine radix table) on the skewed files: every uint32 value (bench/verify_table.sh)
bash $ZBI_ROOT/bench/verify_table.sh > $R/verify_table_run.log 2>&1
echo VERIFY_FINAL_DONE
