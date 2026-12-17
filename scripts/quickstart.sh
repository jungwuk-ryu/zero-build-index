#!/usr/bin/env bash
# From a fresh clone to a checked build, on Linux (x86-64).  Needs: a C++20
# compiler, CMake >= 3.16, Python 3 with numpy.
#
#   bash scripts/quickstart.sh                 20M-key files, random checks, demo, mini benchmark (~2 min)
#   bash scripts/quickstart.sh --full          the official SOSD files instead (200M keys, 1.6 GB of disk)
#   bash scripts/quickstart.sh --exhaustive    also every uint32 value (2^32 queries) per file and call mode
#
# Data goes to $SOSD_DATA (default: data/), scratch files to work/; both are
# ignored by git.  Exit code 0 only if every answer was correct.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); cd "$ROOT"
N=20000000; TAG=20M; EXH=0
for a in "$@"; do
  case $a in
    --full) N=200000000; TAG=200M ;;
    --exhaustive) EXH=1 ;;
    -h|--help) sed -n 2,10p "$0"; exit 0 ;;
    *) echo "unknown option: $a (see --help)"; exit 2 ;;
  esac
done
DATA=${SOSD_DATA:-$ROOT/data}; WORK=$ROOT/work
mkdir -p "$DATA" "$WORK"
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

echo "== 1/5 build (cmake, Release)"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release > "$WORK/cmake.log"
cmake --build build -j "$JOBS" >> "$WORK/cmake.log" || { tail -30 "$WORK/cmake.log"; exit 1; }
echo "   ok: build/zbi build/bench build/verify ..."
python3 compare/test_rs_pair.py

echo "== 2/5 data ($TAG keys per file, in $DATA)"
if [ ! -f "$DATA/uniform_dense_${TAG}_uint32" ] || [ ! -f "$DATA/uniform_sparse_${TAG}_uint32" ]; then
  python3 tools/gen_sosd_uniform.py "$DATA" "$N"
else
  echo "   already there"
fi
FILES="$DATA/uniform_dense_${TAG}_uint32 $DATA/uniform_sparse_${TAG}_uint32"
for f in $FILES; do cat "$f" > /dev/null; done          # page cache warm, as in the project's protocol

echo "== 3/5 correctness (answers against an independent std::lower_bound)"
fail=0; seed=1
for f in $FILES; do
  for mb in 1 5000; do                                  # 1 = one find() per query, 5000 = random batches
    for decl in no yes; do                              # yes = a large declared query count (early models)
      seed=$((seed + 1))
      if [ $decl = yes ]; then line=$(ZBI_EXPECT=1000000000000 build/verify "$f" random 1000000 $seed 8 $mb 2>&1 | tail -1) || fail=1
      else line=$(build/verify "$f" random 1000000 $seed 8 $mb 2>&1 | tail -1) || fail=1; fi
      echo "   $(basename "$f") maxbatch=$mb declared=$decl: $(echo "$line" | grep -o 'checked=[0-9]* .*mismatches=[0-9]*' | sed 's/ found=[0-9]*//')"
    done
  done
  if [ $EXH = 1 ]; then
    for single in 0 1; do
      line=$(ZBI_SINGLE=$single build/verify "$f" exhaustive 2>/dev/null | tail -1) || fail=1
      echo "   $(basename "$f") exhaustive single=$single: $(echo "$line" | grep -o 'checked=[0-9]* .*mismatches=[0-9]*' | sed 's/ present_values=[0-9]*//')"
    done
  fi
done
[ $fail = 0 ] || { echo "   MISMATCH: see the lines above"; exit 1; }

echo "== 4/5 interactive CLI (one line = one command)"
SP="$DATA/uniform_sparse_${TAG}_uint32"
KEYS=$(python3 tools/demo_keys.py "$SP")                # first key, first key + 1, last key, 2^32 - 1
printf '%s\n' "$KEYS" quit | build/zbi "$SP" | sed 's/^/   /'

echo "== 5/5 mini benchmark: total = build + all queries (us), one new process per run"
printf '   %-7s %-8s %-6s %12s %12s %8s\n' data method Q build_us total_us errors
for f in $FILES; do
  ds=$(basename "$f" | cut -d_ -f2)
  for q in 1 1000 100000; do
    qf="$WORK/q_${ds}_${TAG}_$q.bin"
    [ -f "$qf" ] || build/gen_queries "$f" $q 42 "$qf" > /dev/null 2>&1
    for m in zbi bs rs; do
      IFS=, read -r _ _ _ b _ _ t e _ < <(build/bench $m "$f" "$qf" batch 0 --mem-limit 512)
      printf '   %-7s %-8s %-6s %12s %12s %8s\n' "$ds" "$m" "$q" "$b" "$t" "$e"
      [ "$e" = 0 ] || fail=1
    done
  done
done
echo "   (zbi = this index, bs = binary search on a loaded copy, rs = the mid-term RadixSpline; errors must be 0)"
[ $fail = 0 ] && echo "QUICKSTART_OK" || { echo "QUICKSTART_FAILED"; exit 1; }
