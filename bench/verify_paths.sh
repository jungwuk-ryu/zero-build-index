#!/bin/bash
# Every uint32 value (2^32 queries) on ONE file with each answering path forced:
# the sampled model (batch, single), the fine radix table (batch, single) and the
# table's single-query kernel forced down to AVX2 and to SSE2.  A small-file
# stand-in for verify_model.sh / verify_table.sh / verify_simd.sh (used by CI).
#   usage: bash bench/verify_paths.sh FILE        exit 0 iff every run has 0 mismatches
# Runs up to one job per CPU; about 30-60 s per run on a 20M-key file.
. "$(dirname "$0")/env.sh"
f=$1
[ -f "$f" ] || { echo "usage: $0 FILE"; exit 2; }
E=1000000000000                       # a large declared query count: models are bought at once
cfgs=("model,batch|ZBI_NOTABLE=1 ZBI_EXPECT=$E"
      "model,single|ZBI_SINGLE=1 ZBI_NOTABLE=1 ZBI_EXPECT=$E"
      "table,batch|ZBI_EXPECT=$E"
      "table,single|ZBI_SINGLE=1 ZBI_EXPECT=$E"
      "table,single,AVX2|ZBI_SIMD=1 ZBI_SINGLE=1 ZBI_EXPECT=$E"
      "table,single,SSE2|ZBI_SIMD=0 ZBI_SINGLE=1 ZBI_EXPECT=$E")
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cpus=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
for i in "${!cfgs[@]}"; do
  while [ "$(jobs -rp | wc -l)" -ge "$cpus" ]; do wait -n; done
  envs=${cfgs[$i]#*|}
  ( env $envs "$B/verify" "$f" exhaustive > "$tmp/$i.out" 2>/dev/null; echo $? > "$tmp/$i.rc" ) &
done
wait
fail=0
for i in "${!cfgs[@]}"; do
  rc=$(cat "$tmp/$i.rc"); line=$(tail -1 "$tmp/$i.out")
  printf '%-20s exit=%s  %s\n' "${cfgs[$i]%%|*}" "$rc" "$(echo "$line" | grep -o 'checked=[0-9]* .*mismatches=[0-9]*' | sed 's/ present_values=[0-9]*//')"
  [ "$rc" = 0 ] || fail=1
done
[ $fail = 0 ] && echo "VERIFY_PATHS_OK $(basename "$f")" || { echo "VERIFY_PATHS_FAILED $(basename "$f")"; exit 1; }
