#!/bin/bash
# v3: the sampled model (tier 3b) on every uint32 value, forced (no table,
# large declared query count) as batches and as single calls, on the SOSD
# sparse file, the skewed files and a certificate file.  The online ladder
# (probing -> model -> table, no declaration) is covered by the plain
# exhaustive sparse run of verify_final.sh; the table's batch path (one line
# + neighbour) by verify_table.sh.
. "$(dirname "$0")/env.sh"; A=$ZBI_ADV
S=$SOSD_DATA/uniform_sparse_200M_uint32
run() { local cpu=$1 out=$2; shift 2; for f in "$@"; do
  ZBI_NOTABLE=1 ZBI_EXPECT=1000000000000 pin $cpu $B/verify $f exhaustive >> $R/$out 2>/dev/null; echo "exit=$? (batch, model forced, $(basename $f))" >> $R/$out
  ZBI_SINGLE=1 ZBI_NOTABLE=1 ZBI_EXPECT=1000000000000 pin $cpu $B/verify $f exhaustive >> $R/$out 2>/dev/null; echo "exit=$? (single, model forced, $(basename $f))" >> $R/$out
done; }
: > $R/verify_model_0.txt; : > $R/verify_model_1.txt; : > $R/verify_model_2.txt; : > $R/verify_model_3.txt
run 0 verify_model_0.txt $S &
run 1 verify_model_1.txt $A/clusters_10M $A/exponential_10M $A/alldup_1M &
run 2 verify_model_2.txt $A/lognormal_10M $A/outlier_10M $ZBI_ADV_CERT/cert_gaps &
run 3 verify_model_3.txt $A/staircase_10M $ZBI_ADV_CERT/cert_dupruns &
wait
echo VERIFY_MODEL_DONE
