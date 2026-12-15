#!/bin/bash
# Primitive costs of this machine (REPORT 3.6, the ceiling) and ZBI's tier
# prices (REPORT 3.5).  Every measurement is a new process on CPU 1 with the
# data file read just before (page cache hot), as in the R8 protocol.
# Writes results/hw_constants.txt (raw output) and results/hw_constants.json.
# Run it alone: it measures the machine, so nothing else should be running.
set -u
Z=$(cd "$(dirname "$0")/.." && pwd); B=$Z/build; R=$Z/results
S=${SPARSE:-${SOSD_DATA:-$Z/data}/uniform_sparse_200M_uint32}
D=${DENSE:-${SOSD_DATA:-$Z/data}/uniform_dense_200M_uint32}
CPU=${CPU:-1}
mkdir -p "$B"
g++ -O2 -std=c++17 "$Z/bench/io_probe.cpp" -o "$B/io_probe" || exit 1
g++ -O2 -std=c++17 "$Z/bench/mem_floor.cpp" -o "$B/mem_floor" || exit 1
g++ -O2 -std=c++17 "$Z/bench/hw_floor.cpp" -o "$B/hw_floor" || exit 1
g++ -O2 -std=c++17 "$Z/bench/tier_price.cpp" -o "$B/tier_price" || exit 1
out=$R/hw_constants.txt; : > "$out"
pre() { cat "$1" > /dev/null; }
for i in 1 2 3; do pre "$S"; echo "== io_probe rep $i" >> "$out"; taskset -c $CPU "$B/io_probe" "$S" >> "$out"; done
for i in 1 2; do pre "$S"; echo "== mem_floor rep $i" >> "$out"; taskset -c $CPU "$B/mem_floor" "$S" >> "$out"; done
pre "$S"; for i in $(seq 21); do taskset -c $CPU "$B/hw_floor" open "$S" >> "$out"; done
for m in 0 1 2 3; do for i in 1 2 3; do pre "$S"; taskset -c $CPU "$B/hw_floor" scan "$S" $m >> "$out"; done; done
for i in $(seq 10); do pre "$S"; taskset -c $CPU "$B/hw_floor" fresh "$S" 1000 $i >> "$out"; done
for f in "$D" "$S"; do for i in 1 2 3; do
  pre "$f"; echo "== tier_price $(basename "$f") rep $i" >> "$out"; taskset -c $CPU "$B/tier_price" "$f" 50000000 >> "$out"
done; done
# earlier probes of the same machine (if kept) also count: the floor takes the cheapest price seen
python3 "$Z/compare/hw_json.py" "$out" "$R/hw_constants.json" "$S" $( [ -f "$R/hw_constants_pre.txt" ] && echo "$R/hw_constants_pre.txt" )
echo HW_CONSTANTS_DONE
