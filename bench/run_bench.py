#!/usr/bin/env python3
"""Benchmark driver: emulates the project's Windows rules on Linux.

  * one measured run per process (build + present phase + absent phase)
  * single thread pinned to one CPU (--cpu), 512 MB private-memory limit
    (RLIMIT_DATA, set by the benchmark itself = Windows Job object analogue)
  * data files pre-warmed in the page cache (as in the mid-term report) and
    checked for 100 % residency before every run; no CPU-cache scrub by
    default (BENCH_SCRUB=1 enables a 1 GB scrub, which on this VM made the
    following run bimodal, so the reported suite runs without it)
  * methods interleaved per repetition; every answer checked (errors column)
Output: CSV rows appended to results/bench_raw.csv
"""
import csv, os, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))          # repository root
DATA = os.environ.get("SOSD_DATA", f"{ROOT}/data"); QDIR = os.environ.get("ZBI_QUERIES", f"{ROOT}/work/queries")
BENCH = f"{ROOT}/build/bench"; SCRUB = f"{ROOT}/build/scrub"; RES = f"{ROOT}/build/residency"
CPU = os.environ.get("BENCH_CPU", "1")
OUT = f"{ROOT}/results/bench_raw.csv"
FIELDS = ["dataset", "rep", "method", "mode", "Q", "build_us", "present_us", "absent_us", "total_us",
          "errors", "checksum", "peak_ws_mb", "private_mb", "steal_ticks", "wall_s"]

def steal():
    with open("/proc/stat") as f:
        return int(f.readline().split()[8])

def resident(path):
    out = subprocess.run([RES, path], capture_output=True, text=True).stdout
    return float(out.split("resident")[1].split("%")[0])

def warm(ds):
    path = f"{DATA}/uniform_{ds}_200M_uint32"
    if resident(path) < 100.0:
        subprocess.run(f"cat {path} > /dev/null", shell=True, check=True)
    r = resident(path)
    if r < 100.0:
        print(f"WARNING: {path} only {r}% resident", file=sys.stderr)

VARIANTS = {"zbi-map": {"ZBI_BUY": "0"}, "zbi-rent": {"ZBI_NOMAP": "1"}, "zbi-nohint": {"ZBI_NOHINT": "1"},
            "zbi-notable": {"ZBI_NOTABLE": "1"}}

def run(ds, rep, method, mode, q, w):
    qfile = f"{QDIR}/q_{ds}_{q}.bin"
    if os.environ.get("BENCH_SCRUB", "0") == "1":   # optional CPU-cache scrub (perturbs the next run on this VM)
        subprocess.run([SCRUB], check=True)
    env = dict(os.environ); env.update(VARIANTS.get(method, {}))
    exe_method = "zbi" if method.startswith("zbi") else method
    s0 = steal(); t0 = time.time()
    p = subprocess.run([BENCH, exe_method, f"{DATA}/uniform_{ds}_200M_uint32", qfile, mode, "0",
                        "--mem-limit", "512", "--cpu", CPU], capture_output=True, text=True, env=env)
    wall = time.time() - t0; s1 = steal()
    if p.returncode != 0:
        print(f"FAILED {ds} {method} {mode} {q}: {p.stderr.strip()}", file=sys.stderr); return
    f = p.stdout.strip().split(",")
    row = dict(dataset=ds, rep=rep, method=method, mode=f[1], Q=f[2], build_us=f[3], present_us=f[4],
               absent_us=f[5], total_us=f[6], errors=f[7], checksum=f[8], peak_ws_mb=f[9],
               private_mb=f[10], steal_ticks=s1 - s0, wall_s=f"{wall:.2f}")
    w.writerow(row)
    print(f"{ds:6} r{rep} {method:3} {mode:6} Q={q:>8} total={float(f[6])/1000:10.3f} ms  errors={f[7]}", flush=True)

def main():
    plan = []   # (dataset, Q, mode, reps)
    for ds in ("dense", "sparse"):
        for q in (1, 10, 100, 1000, 10000, 100000, 1000000):
            plan.append((ds, q, "batch", 10))
        for q in (1, 10, 100, 1000, 10000):
            plan.append((ds, q, "single", 10))
        plan.append((ds, 10000000, "batch", 5))
        plan.append((ds, 50000000, "batch", 3))
    methods = ("zbi", "bs", "rs")
    if sys.argv[1:2] == ["ablation"]:
        plan = [(ds, q, "batch", 5) for ds in ("dense", "sparse")
                for q in (100, 1000, 10000, 100000, 1000000, 10000000)]
        plan += [(ds, 50000000, "batch", 3, ("zbi", "zbi-nohint", "zbi-notable")) for ds in ("dense", "sparse")]
        methods = ("zbi", "zbi-map", "zbi-rent", "zbi-nohint", "zbi-notable")
        sys.argv = sys.argv[1:]
    only = sys.argv[1:]      # optional filters like dense / sparse / batch / 50000000
    new = not os.path.exists(OUT)
    with open(OUT, "a", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=FIELDS)
        if new: w.writeheader()
        for entry in plan:
            ds, q, mode, reps = entry[:4]
            ms = entry[4] if len(entry) > 4 else methods
            if only and not all(o in (ds, mode, str(q)) for o in only): continue
            warm(ds)
            for rep in range(reps):
                for method in ms:
                    run(ds, rep, method, mode, q, w)
                fh.flush()
            for other in ("dense", "sparse"):
                warm(other)

if __name__ == "__main__":
    main()
