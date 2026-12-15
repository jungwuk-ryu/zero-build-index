# v3 against v2 under the R8 protocol (compare/run_r8proto_v3.sh), and v3
# against the baselines of §5.3 (measured earlier in the same VM: R8, CRR, bs0).
#   python3 compare/r8agg_v3.py results/r8proto > results/r8proto/v3/summary.md
import csv, json, math, os, sys, statistics as stt
root = sys.argv[1]
v3dir = os.path.join(root, "v3")
def load(d):
    rows = list(csv.DictReader(open(os.path.join(d, "samples.csv"), encoding="utf-8-sig")))
    ver = json.load(open(os.path.join(d, "verification.json")))
    man = json.load(open(os.path.join(d, "query_manifest.json")))
    return rows, ver, man
def stats(rows, q, key="total_ms"):
    v = [float(r[key]) for r in rows if int(r["queries"]) == q]
    return stt.mean(v), (stt.stdev(v) if len(v) > 1 else 0.0), len(v)
def fmt(x):
    if x >= 100: return f"{x:,.1f}"
    if x >= 1: return f"{x:.3f}"
    return f"{x:.4f}"
def welch(a, b):
    (ma, sa, na), (mb, sb, nb) = a, b
    se = math.sqrt(sa * sa / na + sb * sb / nb)
    return (ma - mb) / se if se > 0 else float("inf")
out = ["# ZBI v3 vs v2 under the R8 protocol (same session)\n",
       "Each cell: build + all queries, ms, mean ± sd of 10 runs (new process each run, data pre-read before every run, 512 MB limit).",
       "v2/v3 > 1 means v3 is faster; t = Welch statistic of the difference (|t| > 2: the difference exceeds the run-to-run noise).\n"]
for ds in ["dense", "sparse"]:
    out.append(f"\n## {ds}\n")
    data = {m: load(os.path.join(v3dir, f"{ds}-{m}")) for m in ["zbi2", "zbi3", "zbi3_single", "zbi2_single"]}
    hashes = {m: (data[m][2]["hit_sha256"], data[m][2]["miss_sha256"]) for m in data}
    out.append(f"query files identical across the four runs: {len(set(hashes.values())) == 1}; "
               f"mismatches in bench runs: {sum(int(r['mismatches'] or 0) for m in data for r in data[m][0])}; "
               f"verify mismatches: {sum(data[m][1]['result']['mismatches'] for m in data)}; "
               f"max peak commit: v2 {max(int(r['peak_job_commit_bytes']) for m in ['zbi2','zbi2_single'] for r in data[m][0])/1e6:.2f} MB, "
               f"v3 {max(int(r['peak_job_commit_bytes']) for m in ['zbi3','zbi3_single'] for r in data[m][0])/1e6:.2f} MB\n")
    qs = sorted({int(r["queries"]) for r in data["zbi3"][0]})
    for call, a, b in [("batch", "zbi2", "zbi3"), ("single", "zbi2_single", "zbi3_single")]:
        out.append(f"\n### {call}\n")
        out.append("| Q | v2 total | v3 total | v2/v3 | t | v2 build (µs) | v3 build (µs) |")
        out.append("|---:|---:|---:|---:|---:|---:|---:|")
        for q in qs:
            sa, sb = stats(data[a][0], q), stats(data[b][0], q)
            ba, bb = stats(data[a][0], q, "build_ms")[0] * 1e3, stats(data[b][0], q, "build_ms")[0] * 1e3
            out.append(f"| {q:,} | {fmt(sa[0])} ± {fmt(sa[1])} | {fmt(sb[0])} ± {fmt(sb[1])} | {sa[0]/sb[0]:.2f} | {welch(sa, sb):.1f} | {ba:.1f} | {bb:.1f} |")
    # v3 against the earlier baselines (§5.3; same VM, earlier session)
    base = {}
    for m, lab in [("r8", "R8"), ("crr", "CRR batch"), ("crr_single", "CRR single"), ("bs0", "bs0")]:
        d = os.path.join(root, f"{ds}-{m}")
        if os.path.isdir(d): base[lab] = load(d)[0]
    if base:
        out.append(f"\n### v3 against the baselines of §5.3 (earlier session of the same VM)\n")
        out.append("Indicative only: the baselines ran in an earlier session (this VM drifts between sessions), and both v3 columns are\n"
                   "divided into the fastest baseline of any call mode (e.g. CRR batch against v3 single).  Same-session checks: REPORT §7.8.\n")
        out.append("| Q | best baseline (ms) | which | v3 batch | v3 single | best ÷ v3 batch | best ÷ v3 single |")
        out.append("|---:|---:|---|---:|---:|---:|---:|")
        for q in qs:
            cand = {lab: stats(rows, q)[0] for lab, rows in base.items()}
            lab = min(cand, key=cand.get); best = cand[lab]
            vb, vs = stats(data["zbi3"][0], q)[0], stats(data["zbi3_single"][0], q)[0]
            out.append(f"| {q:,} | {fmt(best)} | {lab} | {fmt(vb)} | {fmt(vs)} | {best/vb:,.2f} | {best/vs:,.2f} |")
print("\n".join(out))
