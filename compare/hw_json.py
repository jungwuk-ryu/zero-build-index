#!/usr/bin/env python3
"""Turn the raw output of bench/hw_constants.sh into results/hw_constants.json.

  python3 compare/hw_json.py results/hw_constants.txt results/hw_constants.json DATAFILE [EARLIER.txt ...]

The floor constants (t_open_us, c_pread_us, c_fault_us, c_mlp_ns, t_scan_ms) are the
CHEAPEST value seen in any of the given files: the floor of REPORT 3.6 must stay a
lower bound for every phase of this machine, and its prices drift (REPORT 6-10).
Earlier files (for example results/hw_constants_pre.txt, taken just before the main
benchmark) only need to contain io_probe / mem_floor output; each file's own minimum
is kept as well (<name>_by_file) so the drift is visible.
"""
import json, os, re, statistics as st, sys, time
main_txt = open(sys.argv[1]).read()
files = [sys.argv[1]] + sys.argv[4:]
texts = {f: open(f).read() for f in files}
size = os.path.getsize(sys.argv[3]); regions = size / 65536.0
def nums(pat, txt): return [float(x) for x in re.findall(pat, txt)]
PAT = {
  "c_pread_us": r"pread\s+64 B random: ([\d.]+) us/op",
  "c_mlp_ns": r"random loads, prefetch distance\s+\d+: ([\d.]+) ns/load",
  "c_dep_load_ns": r"dependent random loads \(latency\): ([\d.]+) ns/load",
  "stream_read_ms": r"stream read 800MB: ([\d.]+) ms",
}
by_file = {k: {os.path.basename(f): min(nums(p, t)) for f, t in texts.items() if nums(p, t)} for k, p in PAT.items()}
scan = nums(r"scan_mode \d total_ms ([\d.]+)", main_txt)
fault = [x / regions * 1000.0 for x in nums(r"scan_mode 3 total_ms [\d.]+ map_ms [\d.]+ pre_ms ([\d.]+)", main_txt)]
tier = re.findall(r"== tier_price (\S+) rep \d\nopen [\d.]+ ms \| one key per block \((\d+) blocks\): ([\d.]+) ms.*?table (\d) \(build ([\d.]+) ms\)", main_txt)
d = {
  "t_open_us": min(nums(r"open_fstat_us ([\d.]+)", main_txt)),
  "c_pread_us": min(by_file["c_pread_us"].values()),
  "c_fault_us": round(min(fault), 3),
  "c_mlp_ns": min(by_file["c_mlp_ns"].values()),
  "t_scan_ms": min(scan),
  "file_bytes": size,
  "t_open_us_median": st.median(nums(r"open_fstat_us ([\d.]+)", main_txt)),
  "c_pread_fresh_us_median": st.median(nums(r"fresh_pread64 n \d+ avg_us ([\d.]+)", main_txt)),
  "c_dep_load_ns": min(by_file["c_dep_load_ns"].values()),
  "tier_map_cert_dense_ms_median": st.median(float(t[2]) for t in tier if "dense" in t[0]),
  "tier_map_sparse_ms_median": st.median(float(t[2]) for t in tier if "sparse" in t[0]),
  "tier_table_build_sparse_ms_median": st.median(float(t[4]) for t in tier if "sparse" in t[0]),
  "by_file": by_file,
  "source": "bench/hw_constants.sh, CPU 1, page cache hot, " + time.strftime("%Y-%m-%d %H:%M") +
            "; floor constants are the cheapest value over all repetitions in " + ", ".join(os.path.basename(f) for f in files) +
            " (t_open: new processes, open + fstat)",
}
json.dump(d, open(sys.argv[2], "w"), indent=1)
print(json.dumps(d, indent=1))
