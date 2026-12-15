#!/usr/bin/env python3
"""Summarise results/bench_raw.csv: medians, speedups, 1000x crossover, charts."""
import csv, os, statistics as st, sys, math
from collections import defaultdict
ROOT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "results")
RAW = sys.argv[1] if len(sys.argv) > 1 else "bench_raw.csv"
SUF = sys.argv[2] if len(sys.argv) > 2 else ""
rows = list(csv.DictReader(open(f"{ROOT}/{RAW}")))
# Two phases share the CSV: the main suite (zbi/bs/rs interleaved) and the
# ablation suite appended after it (zbi/zbi-map/zbi-rent interleaved).  Each
# table compares only runs of the same phase: ZBI rows of the ablation phase
# are grouped as "zbi@abl".
abl_start = next((i - 1 for i, r in enumerate(rows) if r["method"] == "zbi-map"), len(rows))
g = defaultdict(list)
for i, r in enumerate(rows):
    m = r["method"] + ("@abl" if i >= abl_start and r["method"] == "zbi" else "")
    g[(r["dataset"], m, r["mode"], int(r["Q"]))].append(r)
def med(key, field):
    v = [float(r[field]) for r in g[key]]
    return st.median(v) if v else float("nan")
def fmt_ms(us):
    ms = us / 1000.0
    return f"{ms:,.3f}" if ms < 10 else (f"{ms:,.1f}" if ms < 1000 else f"{ms:,.0f}")
def fmt_x(x):
    return f"{x:,.0f}x" if x >= 10 else f"{x:.1f}x"
out = []
errors = sum(int(r["errors"]) for r in rows)
out.append(f"runs: {len(rows)}, total answer errors: {errors}\n")
for mode in ("batch", "single"):
    for ds in ("dense", "sparse"):
        qs = sorted({k[3] for k in g if k[0] == ds and k[2] == mode and k[1] in ("zbi", "bs", "rs")})
        if not qs: continue
        out.append(f"\n### {ds} / {mode} (median of runs, ms; speedup = baseline total / ZBI total)\n")
        out.append("| Q | ZBI build | ZBI search | **ZBI total** | BS total | RS total | vs BS | vs RS | ZBI peak WS (MB) | BS/RS peak WS (MB) | runs |")
        out.append("|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
        for q in qs:
            z, b, r_ = (ds, "zbi", mode, q), (ds, "bs", mode, q), (ds, "rs", mode, q)
            zt, bt, rt = med(z, "total_us"), med(b, "total_us"), med(r_, "total_us")
            zb = med(z, "build_us"); zs = med(z, "present_us") + med(z, "absent_us")
            out.append(f"| {q:,} | {zb/1000:.3f} | {fmt_ms(zs)} | **{fmt_ms(zt)}** | {fmt_ms(bt)} | {fmt_ms(rt)} | "
                       f"{fmt_x(bt/zt)} | {fmt_x(rt/zt)} | {med(z,'peak_ws_mb'):.0f} | {med(b,'peak_ws_mb'):.0f}/{med(r_,'peak_ws_mb'):.0f} | {len(g[z])} |")
# 1000x crossover: model T(Q) = build + Q * per_query (fit on small Q) and log-log interpolation
out.append("\n### 1000x crossover (batch)\n")
out.append("| dataset | baseline | B = baseline build (ms) | eps = ZBI build (us) | z = ZBI per query (us) | Q* model = (B - 1000 eps)/(1000 z - b) | Q* measured (interp.) |")
out.append("|---|---|---:|---:|---:|---:|---:|")
for ds in ("dense", "sparse"):
    zb = st.median([float(r["build_us"]) for q in (1, 10, 100, 1000) for r in g[(ds, "zbi", "batch", q)]])
    zq = st.median([(float(r["total_us"]) - float(r["build_us"])) / 1000 for r in g[(ds, "zbi", "batch", 1000)]])
    for m in ("bs", "rs"):
        bb = st.median([float(r["build_us"]) for q in (1, 10, 100, 1000) for r in g[(ds, m, "batch", q)]])
        bq = st.median([(float(r["total_us"]) - float(r["build_us"])) / 1000 for r in g[(ds, m, "batch", 1000)]])
        qstar = (bb - 1000 * zb) / (1000 * zq - bq) if 1000 * zq > bq else float("inf")
        qs = sorted(k[3] for k in g if k[0] == ds and k[1] == "zbi" and k[2] == "batch")
        sp = [(q, med((ds, m, "batch", q), "total_us") / med((ds, "zbi", "batch", q), "total_us")) for q in qs]
        cross = "-"
        for (q0, s0), (q1, s1) in zip(sp, sp[1:]):
            if s0 >= 1000 > s1:
                t = (math.log(s0) - math.log(1000)) / (math.log(s0) - math.log(s1))
                cross = f"{math.exp(math.log(q0) + t * (math.log(q1) - math.log(q0))):,.0f}"
        out.append(f"| {ds} | {m} | {bb/1000:.1f} | {zb:.1f} | {zq:.3f} | {qstar:,.0f} | {cross} |")
# ablation
abl = sorted({k for k in g if k[1] in ("zbi-map", "zbi-rent", "zbi-nohint", "zbi-notable")})
if abl:
    out.append("\n### ablation: access policy, declared-Q prediction and the fine radix table (batch, median total ms)\n")
    out.append("(same phase: the variants interleaved per repetition, 5 runs each; 50M: ZBI, no-hint and no-table only, 3 runs)\n")
    out.append("| dataset | Q | rent-only | map-only | ZBI without Q hint | ZBI without table | **ZBI** | ZBI vs best fixed policy | hint gain | table gain |")
    out.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    def cell(x): return "–" if x != x else fmt_ms(x)
    for ds in ("dense", "sparse"):
        for q in sorted({k[3] for k in abl if k[0] == ds}):
            a, m_, h, t, z = (med((ds, v, "batch", q), "total_us") for v in ("zbi-rent", "zbi-map", "zbi-nohint", "zbi-notable", "zbi@abl"))
            best = min(x for x in (a, m_) if x == x) if (a == a or m_ == m_) else float("nan")
            vs = "–" if best != best else f"{z/best:.2f}x"
            tg = "–" if t != t else f"{t/z:.2f}x"
            out.append(f"| {ds} | {q:,} | {cell(a)} | {cell(m_)} | {cell(h)} | {cell(t)} | **{cell(z)}** | {vs} | {h/z:.2f}x | {tg} |")
open(f"{ROOT}/summary{SUF}.md", "w").write("\n".join(out) + "\n")
print("\n".join(out))
# charts (validated categorical slots, light mode; colors follow the entity across the report's figures)
try:
    import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
except ImportError:
    sys.exit(0)
colors = {"zbi": "#257de0", "bs": "#ee7fac", "rs": "#008a17"}
names = {"zbi": "ZBI (this work)", "bs": "binary search (full pass at build)", "rs": "RadixSpline (mid-term design)"}
short = {"zbi": "ZBI", "bs": "BS", "rs": "RS"}
TEXT, TEXT2, GRID, SURF = "#191919", "#666666", "#e6e6e6", "#ffffff"
def style(ax, title, ylabel):
    ax.set_xscale("log"); ax.set_yscale("log")
    ax.grid(True, which="major", color=GRID, lw=1, ls="-"); ax.set_axisbelow(True)
    for sp in ("top", "right"): ax.spines[sp].set_visible(False)
    for sp in ("left", "bottom"): ax.spines[sp].set_color("#bdbdbd")
    ax.tick_params(colors=TEXT2, labelsize=9)
    ax.set_title(title, color=TEXT, fontsize=11, loc="left")
    ax.set_xlabel("number of queries Q (half present, half absent)", color=TEXT2, fontsize=9)
    ax.set_ylabel(ylabel, color=TEXT2, fontsize=9)
def endlabel(ax, x, y, text):
    ax.annotate(text, (x, y), xytext=(6, 0), textcoords="offset points", va="center", fontsize=8.5, color=TEXT)
fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.8), facecolor=SURF)
for ax, ds in zip(axes, ("dense", "sparse")):
    xmax = 1
    for m in ("bs", "rs", "zbi"):
        qs = sorted(k[3] for k in g if k[0] == ds and k[1] == m and k[2] == "batch")
        if not qs: continue
        ys = [med((ds, m, "batch", q), "total_us") / 1000 for q in qs]
        ax.plot(qs, ys, color=colors[m], lw=2, marker="o", ms=5, mec=SURF, mew=1.2, label=names[m], zorder=3 if m == "zbi" else 2)
        endlabel(ax, qs[-1], ys[-1], f"{short[m]} {ys[-1]:,.0f} ms"); xmax = max(xmax, qs[-1])
    style(ax, f"uniform {ds} 200M uint32: build + search", "ms (median, log)")
    ax.set_xlim(right=xmax * 12)
axes[0].legend(frameon=False, fontsize=8.5, labelcolor=TEXT, loc="lower right")
fig.tight_layout(); fig.savefig(f"{ROOT}/fig_total_vs_q{SUF}.png", dpi=150, facecolor=SURF)
fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.8), facecolor=SURF)
for ax, ds in zip(axes, ("dense", "sparse")):
    qs = sorted(k[3] for k in g if k[0] == ds and k[1] == "zbi" and k[2] == "batch")
    for m in ("bs", "rs"):
        q2 = [q for q in qs if g.get((ds, m, "batch", q))]
        if not q2: continue
        sp = [med((ds, m, "batch", q), "total_us") / med((ds, "zbi", "batch", q), "total_us") for q in q2]
        ax.plot(q2, sp, color=colors[m], lw=2, marker="o", ms=5, mec=SURF, mew=1.2, label=f"{names[m]} / ZBI")
        endlabel(ax, q2[-1], sp[-1], f"vs {short[m]} {sp[-1]:,.1f}x")
    for level, name in ((1000, "1000x"), (1, "1x (equal)")):
        ax.axhline(level, color=TEXT2, lw=1.5, ls=(0, (6, 4)), zorder=1)
        ax.annotate(name, (1, level), xytext=(2, 4), textcoords="offset points", fontsize=8.5, color=TEXT2)
    style(ax, f"uniform {ds}: speed-up of ZBI = baseline total / ZBI total", "speed-up (log)")
    if qs: ax.set_xlim(right=qs[-1] * 12)
axes[0].legend(frameon=False, fontsize=8.5, labelcolor=TEXT, loc="upper right")
fig.tight_layout(); fig.savefig(f"{ROOT}/fig_speedup_vs_q{SUF}.png", dpi=150, facecolor=SURF)
