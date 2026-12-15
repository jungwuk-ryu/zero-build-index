#!/bin/bash
# Every uint32 value (2^32 queries) on ONE file with each answering path forced:
# block anchors, the sampled model, packed leaves and fine radix table (batch, single), plus the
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
      "anchors,batch|ZBI_NOSAM=1 ZBI_NOTABLE=1 ZBI_EXPECT=$E"
      "anchors,single|ZBI_SINGLE=1 ZBI_NOSAM=1 ZBI_NOTABLE=1 ZBI_EXPECT=$E"
      "packed,batch|ZBI_EXPECT=$E"
      "packed,single|ZBI_SINGLE=1 ZBI_EXPECT=$E"
      "table,batch|ZBI_EXPECT=$E"
      "table,single|ZBI_SINGLE=1 ZBI_EXPECT=$E"
      "table,single,AVX2|ZBI_SIMD=1 ZBI_SINGLE=1 ZBI_EXPECT=$E"
      "table,single,SSE2|ZBI_SIMD=0 ZBI_SINGLE=1 ZBI_EXPECT=$E")
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cpus=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
for i in "${!cfgs[@]}"; do
  while [ "$(jobs -rp | wc -l)" -ge "$cpus" ]; do wait -n; done
  envs=${cfgs[$i]#*|}
  route=${cfgs[$i]%%,*}
  if [ "$route" = table ]; then envs="ZBI_NOPACK=1 $envs"; fi
  ( env ZBI_REQUIRE="$route" $envs "$B/verify" "$f" exhaustive > "$tmp/$i.out" 2>/dev/null; echo $? > "$tmp/$i.rc" ) &
done
wait
fail=0
for i in "${!cfgs[@]}"; do
  rc=$(cat "$tmp/$i.rc"); line=$(tail -1 "$tmp/$i.out")
  printf '%-20s exit=%s  %s\n' "${cfgs[$i]%%|*}" "$rc" "$(echo "$line" | grep -o 'checked=[0-9]* .*mismatches=[0-9]*' | sed 's/ present_values=[0-9]*//')"
  [ "$rc" = 0 ] || fail=1
done
# Include an exact 64 KiB file and a near-run with the same endpoints.
# The last prefix is deliberately overloaded, with duplicates on both
# sides of the 56-byte limit. The final leaf has only one legal group.
python3 - "$tmp" <<'PYDATA' || exit 1
import array, pathlib, struct, sys
root = pathlib.Path(sys.argv[1])
def write(name, keys):
    (root / name).write_bytes(struct.pack("<Q", len(keys)) + array.array("I", keys).tobytes())
run = list(range(40, 40 + 16382))
write("run", run)
run[257] = run[256]
write("almost", run)
write("spill", [i * i for i in range(65536)] + [2**32 - 1] * 128)
PYDATA
for mb in 1 5000; do
  ZBI_REQUIRE=direct ZBI_EXPECT=128 "$B/verify" "$tmp/almost" random 10000 42 8 "$mb" || fail=1
  ZBI_REQUIRE=cert ZBI_EXPECT=$E "$B/verify" "$tmp/run" random 10000 42 8 "$mb" || fail=1
  ZBI_NOSAM=1 ZBI_NOTABLE=1 ZBI_REQUIRE=correction ZBI_EXPECT=$E "$B/verify" "$tmp/spill" random 100000 42 8 "$mb" || fail=1
  ZBI_REQUIRE=overflow ZBI_EXPECT=$E "$B/verify" "$tmp/spill" random 100000 42 8 "$mb" || fail=1
done
# On the standard fixture a probe and its 1 MiB neighbour both fit.
# Do not require a particular fault price, which depends on the OS.
if [ "$(wc -c < "$f")" -ge 80000008 ]; then
  ZBI_REQUIRE=price "$B/verify" "$f" random 1000 42 8 1 || fail=1
fi
# On the 20M test file the second 5K batch pays the sampling cost.
# Wait for the third batch to arrive before actually building it.
if [ "$(wc -c < "$f")" -eq 80000008 ]; then
  ZBI_FIXED_BATCH=1 ZBI_REQUIRE=deferred "$B/verify" "$f" random 10000 42 8 5000 || fail=1
  ZBI_FIXED_BATCH=1 ZBI_REQUIRE=model "$B/verify" "$f" random 15000 42 8 5000 || fail=1
fi
# Reject a packed allocation and check that a smaller table can still answer.
( ulimit -d 65536 && ZBI_REQUIRE=table ZBI_EXPECT=$E "$B/verify" "$tmp/spill" random 100000 42 8 5000 ) || fail=1
[ $fail = 0 ] && echo "VERIFY_PATHS_OK $(basename "$f")" || { echo "VERIFY_PATHS_FAILED $(basename "$f")"; exit 1; }
