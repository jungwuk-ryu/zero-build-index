#!/bin/bash
# Random-mix verification of the final build on the SOSD files and on the
# adversarial files: {single find() calls, random batches up to 5000}
# x {default rent-or-buy, rent only (no mapping), map only, default + a large
# declared query count (certificates at the first query instead of after 256)}.
# Usage: verify_all.sh sosd|adv|cert   -> results/verify_random_<which>.txt
. "$(dirname "$0")/env.sh"
V=$B/verify
case "$1" in
  sosd) FILES="$SOSD_DATA/uniform_dense_200M_uint32 $SOSD_DATA/uniform_sparse_200M_uint32"; N=1000000 ;;
  adv)  FILES=$(ls $ZBI_ADV/*); N=200000 ;;
  cert) FILES=$(ls $ZBI_ADV_CERT/*); N=1000000 ;;   # tools/gen_cert_adversarial.py
  *) echo "usage: $0 sosd|adv|cert"; exit 2 ;;
esac
OUT=$R/verify_random_$1.txt; : > $OUT; fail=0; seed=7
for f in $FILES; do
  for mb in 1 5000; do
    for pol in default rent map hint; do
      seed=$((seed + 1))
      case $pol in
        default) line=$($V $f random $N $seed 8 $mb 2>&1) ;;   # 8 = kBuyReads (the default price)
        rent)    line=$(ZBI_NOMAP=1 $V $f random $N $seed 8 $mb 2>&1) ;;
        map)     line=$($V $f random $N $seed 0 $mb 2>&1) ;;
        hint)    line=$(ZBI_EXPECT=1000000000000 $V $f random $N $seed 8 $mb 2>&1) ;;
      esac
      rc=$?; [ $rc -ne 0 ] && fail=1
      echo "$(basename $f) maxbatch=$mb policy=$pol exit=$rc :: $(echo "$line" | tail -1)" | tee -a $OUT
    done
  done
done
echo "ALL_OK=$((1 - fail))" | tee -a $OUT
