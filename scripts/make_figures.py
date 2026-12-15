#!/usr/bin/env python3
"""README figures, drawn from the committed results (no measurement here).

  python3 scripts/make_figures.py          -> docs/figures/<name>.{light,dark}.svg

  total_time   build + all queries vs Q under the R8 protocol, same session:
               R8, CRR, bs0, ZBI (v2) and the floor L of any structure
               (results/ceiling.md, REPORT 3.6, 5.3)
  speedup      ZBI's speed-up over R8 and the largest speed-up any structure
               can have (R8 / L), with the 1000x line (results/ceiling.md)
  v3_vs_v2     paired v2 / v3 time ratio per cell, 95% interval
               (results/r8proto/v3pair/summary.md, REPORT 7.8)

Colors: the categorical slots of the dataviz reference palette (validated for
color-vision deficiency in both modes); every line is also named at its end.
"""
import pathlib, re
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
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


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, make in [("total_time", fig_total_time), ("speedup", fig_speedup), ("v3_vs_v2", fig_v3_vs_v2)]:
        for theme in THEMES:
            fig = make(theme)
            path = OUT / f"{name}.{theme}.svg"
            fig.savefig(path, facecolor=THEMES[theme]["surface"], metadata={"Date": None})
            plt.close(fig)
            print("wrote", path.relative_to(ROOT))


if __name__ == "__main__":
    main()
