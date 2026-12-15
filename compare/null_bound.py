#!/usr/bin/env python3
"""Model-free impossibility certificate under the team's R8 protocol.

The "null" method of zbi_r8bench (ZBI_METHOD=null) is not an index. Inside the
same timers as every other method it does only what every exact method must do
before and while answering: open the data file, read one value of it, read
each query key, and write each answer (it writes the key itself, so its answers
are wrong by design). Any exact method therefore needs at least the null
method's time in every cell, and the largest speed-up any exact method can have
over a measured structure X is at most  mean T_X / min T_null.  Where that is
below 1000, no data structure of any kind is 1000x faster than X in that cell.
Unlike results/ceiling.md, this bound uses no cost model and no constants: it
is measured, under the same runner, limit, CPU, pre-read, order and query files.

  python3 compare/null_bound.py run BENCH RUNNER DATA_DIR QUERY_DIR OUT_ROOT
      runs the null method like compare/run_experiment.py (10 repetitions, Q
      order shuffled with the protocol seed, hit/miss order alternating, the
      data file read sequentially before every run, 512,000,000-byte limit,
      CPU 1 via the runner) and writes OUT_ROOT/{dense,sparse}-null/samples.csv.
      QUERY_DIR/{dense,sparse}/queries.{hit,miss}.bin must be the protocol's
      query files; their sha256 is checked against OUT_ROOT/<ds>-zbi/query_manifest.json.
  python3 compare/null_bound.py table OUT_ROOT > results/null_bound.md
"""
import csv, hashlib, json, os, pathlib, random, statistics as st, subprocess, sys, time

COUNTS = [1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 50000000]
SEED, REPEATS, LIMIT, HIT_RATE = 20261105, 10, 512000000, 0.5
OTHERS = [("r8", "R8"), ("crr", "CRR batch"), ("crr_single", "CRR single"), ("bs0", "bs0"),
          ("zbi", "ZBI batch"), ("zbi_single", "ZBI single")]

def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""): h.update(b)
    return h.hexdigest()

def warm(path):
    with open(path, "rb") as f:
        while f.read(8 * 1024 * 1024): pass

def execute(args, env):
    p = subprocess.run([str(a) for a in args], capture_output=True, text=True, env=env)
    if p.returncode: raise RuntimeError(f"exit {p.returncode}\n{p.stdout}\n{p.stderr}")
    result = json.loads(p.stdout.strip().splitlines()[-1])
    job = next((json.loads(l) for l in p.stderr.splitlines() if l.startswith("{")), None)
    return result, job

def run(bench, runner, data_dir, query_dir, out_root):
    env = dict(os.environ, ZBI_METHOD="null")
    for ds in ("dense", "sparse"):
        data = pathlib.Path(data_dir) / f"uniform_{ds}_200M_uint32"
        hit = pathlib.Path(query_dir) / ds / "queries.hit.bin"
        miss = pathlib.Path(query_dir) / ds / "queries.miss.bin"
        manifest = json.load(open(pathlib.Path(out_root) / f"{ds}-zbi" / "query_manifest.json"))
        same = sha(hit) == manifest["hit_sha256"] and sha(miss) == manifest["miss_sha256"]
        if not same: raise RuntimeError(f"{ds}: query files differ from the protocol's")
        out = pathlib.Path(out_root) / f"{ds}-null"; out.mkdir(parents=True, exist_ok=False)
        json.dump({"bench": str(bench), "bench_sha256": sha(bench), "runner_sha256": sha(runner),
                   "data_sha256_note": "same data file as the protocol runs", "query_files_match_protocol": same,
                   "seed": SEED, "repeats": REPEATS, "limit": LIMIT, "env": {"ZBI_METHOD": "null"}},
                  open(out / "config.json", "w"), indent=2)
        rng, rows = random.Random(SEED), []
        for rep in range(REPEATS):
            counts = COUNTS.copy(); rng.shuffle(counts)
            for q in counts:
                nh = int(q * HIT_RATE); nm = q - nh; order = "hit" if rep % 2 == 0 else "miss"
                warm(data)
                r, j = execute([runner, LIMIT, bench, "bench", data, hit, miss, nh, nm, order], env)
                if not j or j["child_exit_code"] or j["peak_job_commit_bytes"] > LIMIT: raise RuntimeError("runner check failed")
                rows.append(dict(repetition=rep + 1, queries=q, hit_count=nh, miss_count=nm, order=order, **r, **j))
                print(f"{ds} rep {rep + 1} Q={q:,} total={r['total_ms']:.4f} ms (build {r['build_ms']:.4f})", flush=True)
        with open(out / "samples.csv", "w", newline="", encoding="utf-8-sig") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0])); w.writeheader(); w.writerows(rows)

def load(root, name):
    path = pathlib.Path(root) / name / "samples.csv"
    out = {}
    for r in csv.DictReader(open(path, encoding="utf-8-sig")):
        out.setdefault(int(r["queries"]), []).append(float(r["total_ms"]))
    return out

def fmt(x):
    if x >= 100: return f"{x:,.0f}"
    if x >= 10: return f"{x:.1f}"
    if x >= 1: return f"{x:.2f}"
    return f"{x:.3g}"

def table(root):
    print("# Model-free impossibility certificate (null method, R8 protocol)\n")
    print("null = open the data file + read one value (build), then write each key as its answer.")
    print("Every exact method does at least this inside the same timers, so for any exact method Y and any")
    print("measured structure X:  mean T_X / mean T_Y  <=  mean T_X / min T_null  =: S_direct.")
    print("S_direct < 1000 means no data structure of any kind is 1000x faster than X in that cell.")
    print("'robust' marks S_direct < 1000/2.3, i.e. the verdict survives the largest slow-down of random-access")
    print("costs observed on this VM (2.3x) being attributed entirely to the null runs.\n")
    total = impossible = robust = 0
    per_x = {}
    for ds in ("dense", "sparse"):
        N = load(root, f"{ds}-null")
        print(f"## {ds}\n")
        print("| Q | null min (ms) | null median (ms) | " + " | ".join(f"{lab} mean (ms) | S_direct" for _, lab in OTHERS) + " |")
        print("|---:|---:|---:|" + "---:|---:|" * len(OTHERS))
        for q in COUNTS:
            nmin, nmed = min(N[q]), st.median(N[q])
            cells = []
            for key, lab in OTHERS:
                X = load(root, f"{ds}-{key}")
                tx = st.mean(X[q]); s = tx / nmin
                mark = ""
                if key not in ("zbi", "zbi_single"):
                    total += 1
                    if s < 1000:
                        impossible += 1; mark = " **impossible**"
                        per_x.setdefault(lab, []).append((ds, q))
                        if s < 1000 / 2.3: robust += 1; mark = " **impossible (robust)**"
                cells.append(f"{fmt(tx)} | {s:,.1f}x{mark}")
            print(f"| {q:,} | {fmt(nmin)} | {fmt(nmed)} | " + " | ".join(cells) + " |")
        print()
    print(f"Cells against R8 / CRR batch / CRR single / bs0: {total}; S_direct < 1000 in {impossible} "
          f"(robust in {robust}).\n")
    for lab, cs in per_x.items():
        print(f"* {lab}: impossible in " + ", ".join(f"{ds} Q={q:,}" for ds, q in cs))
    print("\nZBI columns are shown for reference: S_direct for ZBI is the factor by which even a structure that")
    print("did no work beyond the null method could still beat ZBI in that cell.")

if __name__ == "__main__":
    if len(sys.argv) == 7 and sys.argv[1] == "run": run(*sys.argv[2:])
    elif len(sys.argv) == 3 and sys.argv[1] == "table": table(sys.argv[2])
    else: sys.exit(__doc__)
