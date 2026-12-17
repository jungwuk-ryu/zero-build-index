#!/usr/bin/env python3
"""README figures, drawn from the committed results (no measurement here).

  python3 scripts/make_figures.py          -> docs/figures/<name>.{light,dark}.svg

  v5_vs_team     paired total-time ratios for the five v5 baselines
  v5_midterm     original midterm RadixSpline / v5 pairs, with planning
  v5_total_time  build + all queries for the reimplemented RadixSpline / v5 pairs

Historical plots (pass --legacy):
  total_time   build + all queries vs Q under the R8 protocol, same session:
               R8, CRR, bs0, ZBI (v2) and the floor L of any structure
               (results/ceiling.md, REPORT 3.6, 5.3)
  speedup      ZBI's speed-up over R8 and the largest speed-up any structure
               can have (R8 / L), with the 1000x line (results/ceiling.md)
  v3_vs_v2     paired v2 / v3 time ratio per cell, 95% interval
               (results/r8proto/v3pair/summary.md, REPORT 7.8)

The v5 panels use the batch measurements in results/v5/ and results/v5_midterm/.
"""
import argparse
import csv
import pathlib
import re
import statistics
from bisect import bisect_right
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Rectangle
from matplotlib.ticker import FixedLocator, NullLocator, FuncFormatter

ROOT = pathlib.Path(__file__).resolve().parents[1]
OUT = ROOT / "docs" / "figures"

THEMES = {
    "light": dict(surface="#ffffff", ink="#191919", ink2="#666666", grid="#e7e7e7", axis="#c2c2c2",
                  series=["#257de0", "#f47230", "#00b894", "#f2a600"]),
    "dark": dict(surface="#191919", ink="#efefef", ink2="#9c9c9c", grid="#303030", axis="#474747",
                 series=["#338ced", "#e76624", "#00a888", "#d28e05"]),
}
plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 10, "svg.fonttype": "path",
                     "axes.titlesize": 11, "axes.titleweight": "bold", "axes.titlelocation": "left"})


def num(s):
    return float(s.replace(",", "").replace("x", ""))


def ceiling_tables():
    """{(dataset, mode): {column: [values]}} from results/ceiling.md."""
    out, cur, head = {}, None, None
    for line in (ROOT / "results" / "ceiling.md").read_text().splitlines():
        m = re.match(r"### (dense|sparse) / (batch|single)", line)
        if m:
            cur, head = (m.group(1), m.group(2)), None; out[cur] = {}; continue
        if cur and line.startswith("| Q |"):
            head = [c.strip() for c in line.strip("|").split("|")]; continue
        if cur and head and line.startswith("| ") and not line.startswith("|---"):
            cells = [c.strip() for c in line.strip("|").split("|")]
            for h, c in zip(head, cells):
                out[cur].setdefault(h, []).append(c)
        elif cur and head and not line.strip():
            cur = None
    return out


def crossovers():
    """{dataset: (ZBI's largest Q with 1000x over R8, the bound's)} for batch calls, from results/ceiling.md."""
    out = {}
    for line in (ROOT / "results" / "ceiling.md").read_text().splitlines():
        m = re.match(r"\| (dense|sparse) \| batch \| R8 \| ([\d,]+) \| ([\d,]+) \|", line)
        if m:
            out[m.group(1)] = (num(m.group(2)), num(m.group(3)))
    return out


def paired():
    """{(dataset, mode): [(Q, ratio, lo, hi)]} from the v2/v3 paired summary."""
    out, cur = {}, None
    for line in (ROOT / "results" / "r8proto" / "v3pair" / "summary.md").read_text().splitlines():
        m = re.match(r"## (dense|sparse) (batch|single)", line)
        if m:
            cur = (m.group(1), m.group(2)); out[cur] = []; continue
        m = re.match(r"\| ([\d,]+) \| [\d.]+ \| [\d.]+ \| ([\d.]+) \| ([\d.]+)–([\d.]+) \|", line)
        if cur and m:
            out[cur].append((num(m.group(1)), float(m.group(2)), float(m.group(3)), float(m.group(4))))
    return out


def style(ax, t):
    ax.set_facecolor(t["surface"])
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(t["axis"])
    ax.tick_params(colors=t["ink2"], labelsize=9, length=3, color=t["axis"])
    ax.grid(True, which="major", color=t["grid"], linewidth=0.6)
    ax.set_axisbelow(True)
    ax.title.set_color(t["ink"])
    ax.xaxis.label.set_color(t["ink2"]); ax.yaxis.label.set_color(t["ink2"])


def qaxis(ax):
    ax.set_xscale("log")
    ax.xaxis.set_major_locator(FixedLocator([1, 10, 100, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8]))
    ax.xaxis.set_minor_locator(NullLocator())
    ax.xaxis.set_major_formatter(FuncFormatter(lambda v, _: {1: "1", 10: "10", 100: "100", 1e3: "1K", 1e4: "10K",
                                                            1e5: "100K", 1e6: "1M", 1e7: "10M", 1e8: "100M"}.get(v, "")))
    ax.set_xlim(0.7, 7e7)
    ax.set_xlabel("queries Q")


def end_labels(ax, fig, items, t, gap_px=13):
    """Name each line at its right end; nudge labels apart vertically (display space)."""
    fig.canvas.draw()
    pts = []
    for text, x, y, color in items:
        px, py = ax.transData.transform((x, y))
        pts.append([py, px, text, color])
    pts.sort()
    for i in range(1, len(pts)):
        if pts[i][0] - pts[i - 1][0] < gap_px:
            pts[i][0] = pts[i - 1][0] + gap_px
    to_fig = fig.transFigure.inverted()
    x0 = ax.bbox.x1                                   # labels sit just outside the plot's right edge
    for py, px, text, color in pts:
        mx, my = to_fig.transform((x0 + 9, py))
        tx, ty = to_fig.transform((x0 + 16, py))
        fig.add_artist(plt.Line2D([mx], [my], marker="s", markersize=5, color=color, transform=fig.transFigure))
        fig.text(tx, ty, text, color=t["ink"], fontsize=9, va="center", ha="left")


def fig_total_time(theme):
    t = THEMES[theme]; data = ceiling_tables()
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.2), facecolor=t["surface"], sharey=True)
    fig.subplots_adjust(left=0.07, right=0.83, wspace=0.55, top=0.88, bottom=0.13)
    labels = []
    series = [("ZBI (v2)", "ZBI", 0, 2.2), ("R8 (team)", "R8", 1, 1.6), ("CRR", "CRR", 2, 1.6), ("bs0: no index", "bs0", 3, 1.6)]
    for ax, ds in zip(axes, ["dense", "sparse"]):
        d = data[(ds, "batch")]; q = [num(v) for v in d["Q"]]
        style(ax, t); qaxis(ax); ax.set_yscale("log"); ax.set_ylim(1e-3, 3e4)
        items = []
        for label, col, slot, lw in series:
            y = [num(v) for v in d[col]]
            ax.plot(q, y, color=t["series"][slot], linewidth=lw, marker="o", markersize=4.5,
                    markeredgecolor=t["surface"], markeredgewidth=0.8, zorder=3 if col == "ZBI" else 2)
            items.append((label, q[-1], y[-1], t["series"][slot]))
        floor = [num(v) for v in d["floor L"]]
        ax.plot(q, floor, color=t["ink2"], linewidth=1.2, linestyle=(0, (4, 3)), zorder=1)
        items.append(("floor: any structure", q[-1], floor[-1], t["ink2"]))
        ax.set_title(f"uniform {ds} (200M keys), batch")
        if ds == "dense":
            ax.set_ylabel("total time, build + all queries (ms, log)")
        ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:g}"))
        labels.append((ax, items))
    for ax, items in labels:
        end_labels(ax, fig, items, t)
    return fig


def fig_speedup(theme):
    t = THEMES[theme]; data = ceiling_tables()
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.0), facecolor=t["surface"], sharey=True)
    fig.subplots_adjust(left=0.09, right=0.83, wspace=0.55, top=0.88, bottom=0.13)
    labels = []
    for ax, ds in zip(axes, ["dense", "sparse"]):
        d = data[(ds, "batch")]; q = [num(v) for v in d["Q"]]
        s = [num(v.split(" ")[0]) for v in d["S vs R8 (max)"]]
        smax = [num(v.split("(")[1].rstrip(")")) for v in d["S vs R8 (max)"]]
        style(ax, t); qaxis(ax); ax.set_yscale("log"); ax.set_ylim(1, 3e5)
        ax.axhline(1000, color=t["axis"], linewidth=1.0)
        ax.annotate("1000x", (1.0, 1000), xytext=(0, 4), textcoords="offset points", color=t["ink2"], fontsize=9)
        ax.plot(q, smax, color=t["ink2"], linewidth=1.2, linestyle=(0, (4, 3)))
        ax.plot(q, s, color=t["series"][0], linewidth=2.2, marker="o", markersize=4.5,
                markeredgecolor=t["surface"], markeredgewidth=0.8)
        zq, bq = crossovers()[ds]          # largest Q with 1000x: ZBI measured, any structure (bound)
        for qx, off, ha in [(zq, (-6, -14), "right"), (bq, (6, 5), "left")]:
            ax.plot([qx], [1000], marker="o", markersize=6, markerfacecolor=t["surface"],
                    markeredgecolor=t["ink"], markeredgewidth=1.2, zorder=4)
            ax.annotate(f"Q = {qx:,.0f}", (qx, 1000), xytext=off, textcoords="offset points",
                        color=t["ink"], fontsize=9, ha=ha)
        labels.append((ax, [("ZBI v2 (measured)", q[-1], s[-1], t["series"][0]),
                             ("upper bound,\nany structure", q[-1], smax[-1], t["ink2"])]))
        ax.set_title(f"uniform {ds}, batch: speed-up over R8")
        if ds == "dense":
            ax.set_ylabel("R8 time / time (log)")
        ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,.0f}x"))
    for ax, items in labels:
        end_labels(ax, fig, items, t, gap_px=24)
    return fig


def fig_v3_vs_v2(theme):
    t = THEMES[theme]; data = paired()
    fig, axes = plt.subplots(2, 2, figsize=(10.5, 6.2), facecolor=t["surface"], sharex=True, sharey=True)
    c = t["series"][0]
    for ax, key in zip(axes.flat, [("dense", "batch"), ("dense", "single"), ("sparse", "batch"), ("sparse", "single")]):
        style(ax, t); qaxis(ax); ax.set_yscale("log"); ax.set_ylim(0.7, 2.6)
        ax.yaxis.set_major_locator(FixedLocator([0.8, 1, 1.25, 1.5, 2, 2.5]))
        ax.yaxis.set_minor_locator(NullLocator())
        ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:g}x"))
        ax.axhline(1.0, color=t["axis"], linewidth=1.2)
        for q, r, lo, hi in data[key]:
            sig = lo > 1.0
            ax.plot([q, q], [lo, hi], color=c, linewidth=1.6, alpha=1.0 if sig else 0.55, solid_capstyle="round")
            ax.plot([q], [r], marker="o", markersize=7, markeredgewidth=1.6, markeredgecolor=c,
                    markerfacecolor=c if sig else t["surface"], zorder=3)
            if sig:
                ax.annotate(f"{r:.2f}", (q, hi), xytext=(0, 4), textcoords="offset points", ha="center",
                            fontsize=8, color=t["ink"])
        nsig = sum(1 for _, _, lo, _ in data[key] if lo > 1.0)
        ax.set_title(f"{key[0]}, {key[1]}  ({nsig} of 9 faster)")
        if key[1] == "batch":
            ax.set_ylabel("v2 time / v3 time")
        if key[0] == "dense":
            ax.set_xlabel("")
    # legend for the two point styles (secondary encoding: filled = interval above 1)
    h1 = plt.Line2D([], [], marker="o", linestyle="", markersize=7, color=c, markeredgecolor=c)
    h2 = plt.Line2D([], [], marker="o", linestyle="", markersize=7, markerfacecolor=t["surface"], markeredgecolor=c)
    leg = fig.legend([h1, h2], ["v3 faster: whole 95% interval above 1", "interval includes 1 (no difference shown)"],
                     loc="upper right", ncol=2, frameon=False, fontsize=9, bbox_to_anchor=(0.98, 1.0))
    for txt in leg.get_texts():
        txt.set_color(t["ink2"])
    fig.subplots_adjust(left=0.08, right=0.98, wspace=0.12, hspace=0.32, top=0.88, bottom=0.09)
    return fig


BASELINES = {"rs": "RS (reimpl.)", "r8": "R8", "crr": "CRR", "bs": "BS", "bs0": "bs0"}
QUERIES = {1: "1", 10: "10", 100: "100", 1000: "1K", 10000: "10K", 30000: "30K",
           100000: "100K", 1000000: "1M", 10000000: "10M", 50000000: "50M"}


def v5_pairs(archive, refs):
    """Keep v5 times paired with their own reference and repetition."""
    out = {}
    for ref in refs:
        samples = {}
        with (ROOT / "results" / archive / ref / "samples.csv").open(newline="") as f:
            for r in csv.DictReader(f):
                key = (r["dataset"], int(r["queries"]), int(r["repetition"]), r["program"])
                if r["call"] != "batch" or key in samples:
                    raise ValueError(f"Unexpected or duplicate sample in {ref}: {key}")
                samples[key] = float(r["total_ms"])
        if len(samples) != 2 * len(QUERIES) * 4 * 2:
            raise ValueError(f"Expected four complete pairs per dataset and query count for {ref}")
        for ds in ("dense", "sparse"):
            for q in QUERIES:
                a = [samples[ds, q, i, ref] for i in range(1, 5)]
                b = [samples[ds, q, i, "v5"] for i in range(1, 5)]
                ratio = statistics.geometric_mean(x / y for x, y in zip(a, b))
                out[ds, ref, q] = (statistics.mean(a), statistics.mean(b), ratio)
    return out


def fig_v5_team(theme, pairs):
    """A common stepped colour scale, with a numeric label in every cell."""
    t = THEMES[theme]
    colors = (["#edf5f6", "#d1ece9", "#9edcd4", "#58c2b6", "#137772", "#074d51"]
              if theme == "light" else
              ["#213238", "#24454b", "#25575a", "#236c6b", "#63c9b7", "#b2eee1"])
    fig, axes = plt.subplots(2, 1, figsize=(11, 5.1), facecolor=t["surface"])
    fig.subplots_adjust(left=.127, right=.991, top=.905, bottom=.02, hspace=.245)
    for ax, ds in zip(axes, ("dense", "sparse")):
        ax.set(xlim=(0, len(QUERIES)), ylim=(len(BASELINES), 0))
        ax.axis("off")
        ax.text(-.12, 1.11, ds.upper(), transform=ax.transAxes, color=t["ink"],
                fontsize=12, fontweight="bold", va="center")
        for x, label in enumerate(QUERIES.values()):
            ax.text(x + .5, -.54, label, ha="center", va="center", color=t["ink2"], fontweight="bold")
        for y, (ref, label) in enumerate(BASELINES.items()):
            ax.text(-.14, y + .5, label, ha="right", va="center", color=t["ink"], fontsize=10)
            for x, q in enumerate(QUERIES):
                ratio = pairs[ds, ref, q][2]
                level = bisect_right([2, 5, 10, 100, 1000], ratio)
                ax.add_patch(Rectangle((x, y), 1, 1, facecolor=colors[level], edgecolor=t["surface"], lw=2))
                digits = 2 if ratio < 100 else 1 if ratio < 1000 else 0
                ink = "#10282d" if (level < 4) == (theme == "light") else "#ffffff"
                ax.text(x + .5, y + .5, f"{ratio:,.{digits}f}×", color=ink, ha="center", va="center")
    return fig


def fig_v5_time(theme, pairs, ref, label):
    """Use only the v5 trials paired with the selected RadixSpline version."""
    t = THEMES[theme]
    fig, axes = plt.subplots(1, 2, figsize=(11, 3.8), facecolor=t["surface"], sharey=True)
    fig.subplots_adjust(left=.076, right=.974, top=.81, bottom=.16, wspace=.11)
    for ax, ds in zip(axes, ("dense", "sparse")):
        style(ax, t)
        qaxis(ax)
        ax.set_xticks(list(QUERIES), labels=list(QUERIES.values()), fontsize=8)
        ax.set_yscale("log")
        ax.set_ylim(.01, 30000)
        ax.yaxis.set_major_locator(FixedLocator([.01, .1, 1, 10, 100, 1000, 10000]))
        ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,g}"))
        ax.yaxis.set_minor_locator(NullLocator())
        ax.set_title(ds.upper(), pad=10, color=t["ink"])
        for idx, name, marker in [(1, "ZBI v5", "o"), (0, label, "s")]:
            values = [pairs[ds, ref, q][idx] for q in QUERIES]
            ax.plot(list(QUERIES), values, color=t["series"][1-idx], label=name,
                    marker=marker, markersize=6, markeredgecolor=t["surface"], linewidth=2)
    axes[0].set_ylabel("Build + search (ms)")
    handles, names = axes[0].get_legend_handles_labels()
    fig.legend(handles, names, loc="upper center", ncol=2, frameon=False, labelcolor=t["ink"])
    return fig


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--legacy", action="store_true", help="regenerate the historical v2 and v3 charts")
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    if args.legacy:
        plots = [("total_time", fig_total_time), ("speedup", fig_speedup), ("v3_vs_v2", fig_v3_vs_v2)]
    else:
        plt.rcParams["svg.hashsalt"] = "zbi-v5"
        pairs = v5_pairs("v5", BASELINES)
        midterm = v5_pairs("v5_midterm", ["rs_team"])
        plots = [("v5_vs_team", lambda theme: fig_v5_team(theme, pairs)),
                 ("v5_total_time", lambda theme: fig_v5_time(theme, pairs, "rs", "RadixSpline (reimplemented)")),
                 ("v5_midterm", lambda theme: fig_v5_time(theme, midterm, "rs_team", "RadixSpline (midterm)"))]
    for name, make in plots:
        for theme in THEMES:
            fig = make(theme)
            path = OUT / f"{name}.{theme}.svg"
            fig.savefig(path, facecolor=THEMES[theme]["surface"], metadata={"Date": None})
            plt.close(fig)
            if not args.legacy:
                # Matplotlib leaves spaces at the ends of SVG path lines.
                svg = path.read_text(encoding="utf-8")
                path.write_text(re.sub(r"[ \t]+$", "", svg, flags=re.M), encoding="utf-8")
            print("wrote", path.relative_to(ROOT))


if __name__ == "__main__":
    main()
