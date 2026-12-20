#!/usr/bin/env python3
"""Latency -> P&L curves from results/latency/summary.json -> docs/latency_value.png"""
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parents[2]
S = json.loads((ROOT / "engine/results/latency/summary.json").read_text())
SHOW = {"take_imb_95": ("Taker: imbalance ≥ 0.95", "#2a6fdb"), "make_join": ("Maker: join best bid/ask", "#d9822b"),
        "take_sweep": ("Taker: follow a sweep", "#8a8f98")}
X0 = 0.3   # where latency 0 is drawn on the log axis (µs)


def series(name, key, idx=None):
    xs, ys = [], []
    for r in S["rows"]:
        if r["strategy"] != name:
            continue
        xs.append(max(r["latency_ns"] / 1000, X0))
        v = r[key] if idx is None else r[key][idx]
        ys.append(v)
    return xs, ys


fig, ax = plt.subplots(1, 2, figsize=(12, 4.6))
for name, (label, c) in SHOW.items():
    x, y = series(name, "markout_per_fill", 1)
    ax[0].plot(x, y, "o-", color=c, label=label, ms=4)
    if name != "take_sweep":
        x, y = series(name, "fills_per_hour")
        y0 = y[0]
        ax[1].plot(x, [v / y0 * 100 for v in y], "o-", color=c, label=label, ms=4)
for a in ax:
    a.set_xscale("log")
    a.set_xlabel("reaction latency (µs, log; leftmost point = 0)")
    a.axvspan(0.06, 0.3, color="#3ccb7f", alpha=0.15, lw=0)
    a.axvspan(3, 18, color="#7a3fb0", alpha=0.12, lw=0)
    a.axvspan(83, 559, color="#e05252", alpha=0.10, lw=0)
    a.grid(alpha=0.3)
ax[0].set_ylabel("P&L per fill, 1 s markout (ES ticks)")
ax[0].set_title("Value per trade falls between ~30 µs and 1 ms")
ax[1].set_ylabel("fills, % of the fastest copy")
ax[1].set_title("Opportunities lost to slower reaction")
ax[0].legend(fontsize=8, loc="lower left")
ax[1].text(0.32, 52, "engine\n0.06–0.3 µs", fontsize=7, color="#11905a")
ax[1].text(3.2, 52, "Linux net\np50–p99", fontsize=7, color="#7a3fb0")
ax[1].text(90, 52, "Mac OS\np99 tail", fontsize=7, color="#b03030")
fig.suptitle(f"What speed is worth — ES front month, {len(S['days'])} days, {S['hours']:.0f} h, one contract, no fees", fontsize=11)
fig.tight_layout()
out = ROOT / "docs/latency_value.png"
fig.savefig(out, dpi=150)
print(out)
