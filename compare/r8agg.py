# Aggregate the R8-protocol runs (compare/run_r8proto.sh) into markdown tables.
#   python3 compare/r8agg.py results/r8proto > results/r8proto/summary.md
import csv, json, os, sys, statistics as stt
root = sys.argv[1]
methods = [m for m in ["r8", "crr", "crr_single", "zbi", "zbi_single", "bs0"] if os.path.isdir(os.path.join(root, f"dense-{m}"))]
label = {"r8": "R8", "crr": "CRR batch", "crr_single": "CRR single", "zbi": "ZBI batch", "zbi_single": "ZBI single", "bs0": "bs0"}
out = []
def load(ds, m):
    d = os.path.join(root, f"{ds}-{m}")
    rows = list(csv.DictReader(open(os.path.join(d, "samples.csv"), encoding="utf-8-sig")))
    ver = json.load(open(os.path.join(d, "verification.json")))
    man = json.load(open(os.path.join(d, "query_manifest.json")))
    return rows, ver, man
def fmt(x):
    if x >= 100: return f"{x:,.1f}"
    if x >= 1: return f"{x:.3f}"
    return f"{x:.4f}"
def ratio(a, b):
    r = a / b
    return f"{r:,.0f}x" if r >= 10 else f"{r:.2f}x"
for ds in ["dense", "sparse"]:
    data = {m: load(ds, m) for m in methods}
    hashes = {m: (data[m][2]["hit_sha256"], data[m][2]["miss_sha256"]) for m in methods}
    same = len(set(hashes.values())) == 1
    out.append(f"\n### {ds}  (query files identical across methods: {same}; seed {data[methods[0]][2]['seed']})\n")
    out.append("| method | samples | mismatches (bench) | verify mismatches | verify peak commit (MB) | max peak commit in runs (MB) | max peak WS (MB) |")
    out.append("|---|---:|---:|---:|---:|---:|---:|")
    for m in methods:
        rows, ver, man = data[m]
        mm = sum(int(r["mismatches"] or 0) for r in rows)
        pc = max(int(r["peak_job_commit_bytes"]) for r in rows) / 1e6
        ws = max(int(r["peak_working_set_bytes"]) for r in rows) / 1e6
        out.append(f"| {label[m]} | {len(rows)} | {mm} | {ver['result']['mismatches']} | {ver['job']['peak_job_commit_bytes']/1e6:.2f} | {pc:.2f} | {ws:.1f} |")
    qs = sorted({int(r["queries"]) for r in data[methods[0]][0]})
    def col(m, q, key="total_ms"):
        v = [float(r[key]) for r in data[m][0] if int(r["queries"]) == q]
        return stt.mean(v), (stt.stdev(v) if len(v) > 1 else 0.0)
    out.append("\nbuild + all queries, ms, mean ± sd of 10 runs (each run a new process)\n")
    hdr = "| Q | " + " | ".join(label[m] for m in methods) + " |"
    out.append(hdr); out.append("|---:|" + "---:|" * len(methods))
    for q in qs:
        cells = []
        for m in methods:
            mu, sd = col(m, q); cells.append(f"{fmt(mu)} ± {fmt(sd)}")
        out.append(f"| {q:,} | " + " | ".join(cells) + " |")
    out.append("\nbuild part of the above (ms, mean)\n")
    out.append(hdr); out.append("|---:|" + "---:|" * len(methods))
    for q in qs:
        out.append(f"| {q:,} | " + " | ".join(fmt(col(m, q, "build_ms")[0]) for m in methods) + " |")
    pairs = [(a, b) for a, b in [("r8", "zbi"), ("crr", "zbi"), ("bs0", "zbi"), ("r8", "zbi_single"), ("crr_single", "zbi_single")] if a in methods and b in methods]
    out.append("\nspeed-up (ratio of mean totals; > 1 means the second is faster)\n")
    out.append("| Q | " + " | ".join(f"{label[a]} / {label[b]}" for a, b in pairs) + " |")
    out.append("|---:|" + "---:|" * len(pairs))
    for q in qs:
        out.append(f"| {q:,} | " + " | ".join(ratio(col(a, q)[0], col(b, q)[0]) for a, b in pairs) + " |")
print("\n".join(out))
