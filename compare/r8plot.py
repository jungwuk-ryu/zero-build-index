# Figures for the R8-protocol comparison (compare/run_r8proto.sh):
#   results/r8proto/fig_r8proto_total.png    build + all queries vs Q (mean of 10 runs)
#   results/r8proto/fig_r8proto_speedup.png  speed-up of ZBI over each method vs Q, with 1x and 1000x lines
#   python3 compare/r8plot.py results/r8proto
import csv, os, sys, statistics as st
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

root = sys.argv[1]
# Colors follow the entity across all figures of the report (validated categorical slots, light mode).
COLOR = {"zbi": "#257de0", "r8": "#f47230", "crr": "#00b894", "bs0": "#f2a600"}
NAME = {"zbi": "ZBI (this work)", "r8": "R8 (team code)", "crr": "CRR (re-implemented)", "bs0": "bs0 (no build, binary search)"}
TEXT, TEXT2, GRID, SURF = "#191919", "#666666", "#e6e6e6", "#ffffff"

def means(ds, m):
    path = os.path.join(root, f"{ds}-{m}", "samples.csv")
    if not os.path.exists(path): return {}
    rows = list(csv.DictReader(open(path, encoding="utf-8-sig")))
    out = {}
    for r in rows: out.setdefault(int(r["queries"]), []).append(float(r["total_ms"]))
    return {q: st.mean(v) for q, v in out.items()}

def style(ax, title):
    ax.set_xscale("log"); ax.set_yscale("log")
    ax.grid(True, which="major", color=GRID, lw=1, ls="-"); ax.set_axisbelow(True)
    for s in ("top", "right"): ax.spines[s].set_visible(False)
    for s in ("left", "bottom"): ax.spines[s].set_color("#bdbdbd")
    ax.tick_params(colors=TEXT2, labelsize=9)
    ax.set_title(title, color=TEXT, fontsize=11, loc="left")
    ax.set_xlabel("number of queries Q (half present, half absent)", color=TEXT2, fontsize=9)

def endlabel(ax, x, y, text):
    ax.annotate(text, (x, y), xytext=(6, 0), textcoords="offset points", va="center", fontsize=8.5, color=TEXT)

data = {ds: {m: means(ds, m) for m in ("zbi", "r8", "crr", "bs0")} for ds in ("dense", "sparse")}

# total time
fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.8), facecolor=SURF)
for ax, ds in zip(axes, ("dense", "sparse")):
    for m in ("r8", "crr", "bs0", "zbi"):
        d = data[ds][m]
        if not d: continue
        qs = sorted(d)
        ax.plot(qs, [d[q] for q in qs], color=COLOR[m], lw=2, solid_joinstyle="round", solid_capstyle="round",
                marker="o", ms=5, mec=SURF, mew=1.2, label=NAME[m], zorder=3 if m == "zbi" else 2)
        endlabel(ax, qs[-1], d[qs[-1]], f"{NAME[m].split(' (')[0]} {d[qs[-1]]:,.0f} ms")
    style(ax, f"uniform {ds} 200M uint32: build + search, ms (mean of 10 runs, log)")
    ax.set_xlim(right=max(max(d) for d in data[ds].values() if d) * 12)
axes[0].legend(frameon=False, fontsize=8.5, labelcolor=TEXT, loc="lower right")
fig.tight_layout(); fig.savefig(os.path.join(root, "fig_r8proto_total.png"), dpi=150, facecolor=SURF)

# speed-up of ZBI over each method
fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.8), facecolor=SURF)
for ax, ds in zip(axes, ("dense", "sparse")):
    z = data[ds]["zbi"]
    for m in ("r8", "crr", "bs0"):
        d = data[ds][m]
        if not d or not z: continue
        qs = sorted(q for q in d if q in z)
        sp = [d[q] / z[q] for q in qs]
        ax.plot(qs, sp, color=COLOR[m], lw=2, marker="o", ms=5, mec=SURF, mew=1.2, label=f"{NAME[m]} / ZBI")
        endlabel(ax, qs[-1], sp[-1], f"vs {NAME[m].split(' (')[0]} {sp[-1]:,.1f}x")
    for level, name in ((1000, "1000x"), (1, "1x (equal)")):
        ax.axhline(level, color=TEXT2, lw=1.5, ls=(0, (6, 4)), zorder=1)
        ax.annotate(name, (1, level), xytext=(2, 4), textcoords="offset points", fontsize=8.5, color=TEXT2)
    style(ax, f"uniform {ds}: speed-up of ZBI = method total / ZBI total (log)")
    ax.set_xlim(right=max(z) * 12)
axes[0].legend(frameon=False, fontsize=8.5, labelcolor=TEXT, loc="upper right")
fig.tight_layout(); fig.savefig(os.path.join(root, "fig_r8proto_speedup.png"), dpi=150, facecolor=SURF)
print("figures written")
