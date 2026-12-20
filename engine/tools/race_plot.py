#!/usr/bin/env python3
"""Race figures from results/races -> docs/latency_races.png"""
import json
from datetime import datetime, timedelta, timezone
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parents[2]
R = ROOT / "engine/results/races"
S = json.loads((R / "summary.json").read_text())
bins = S["bins_us"]
labels = [f"{bins[i]:g}–{bins[i + 1]:g}" for i in range(len(bins) - 1)]

fig, ax = plt.subplots(1, 3, figsize=(16, 4.6), gridspec_kw={"width_ratios": [1.2, 1.2, 1]})
w100, w500 = S["windows"][0], S["windows"][1]
k = 9   # bins up to 500 µs
x = range(k)
tot = sum(w100["gap12_hist"][:k])
ax[0].bar([i - 0.2 for i in x], [v / tot * 100 for v in w100["gap12_hist"][:k]], 0.4, color="#2a6fdb", label="100 µs window")
tot = sum(w500["gap12_hist"][:k])
ax[0].bar([i + 0.2 for i in x], [v / tot * 100 for v in w500["gap12_hist"][:k]], 0.4, color="#d9822b", label="500 µs window")
ax[0].set_xticks(list(x), labels[:k], rotation=45, fontsize=8)
ax[0].set_xlabel("µs")
ax[0].set_ylabel("% of races")
ax[0].set_title("Gap between the 1st and 2nd racer")
ax[0].legend(fontsize=8)


def ct(s, off):
    return datetime.fromtimestamp(s, timezone.utc) + timedelta(hours=off)


for day, label, c in (("20250319", "Mar 19 (FOMC 13:00 CT)", "#7a3fb0"), ("20250407", "Apr 7 (tariff selloff)", "#e05252"),
                      ("20250327", "Mar 27 (ordinary day)", "#8a8f98")):
    j = json.loads((R / f"{day}.json").read_text())
    ts = [ct(b["start_utc_s"], -5) for b in j["buckets"]]
    hrs = [t.hour + t.minute / 60 for t in ts]
    ax[1].plot(hrs, [b["races"] / 10 for b in j["buckets"]], "o-", ms=3, color=c, label=label)
ax[1].set_xlabel("Central time (hour)")
ax[1].set_ylabel("races per minute (500 µs window)")
ax[1].set_title("Races follow news and volatility")
ax[1].legend(fontsize=8)
ax[1].grid(alpha=0.3)

ex = json.loads((R / "20250319.json").read_text())["examples"]
e = max(ex, key=lambda r: len(r["events"]))
for i, a in enumerate(e["events"]):
    if a["take"]:
        ax[2].barh(i, 1, left=a["dt_us"], height=0.6, color="#2a6fdb")
        ax[2].text(a["dt_us"] + 3, i, f"take {a['take']}", va="center", fontsize=7)
    else:
        ax[2].barh(i, 1, left=a["dt_us"], height=0.6, color="#d9822b")
        ax[2].text(a["dt_us"] + 3, i, f"cancel x{a['cancels']}", va="center", fontsize=7)
ax[2].invert_yaxis()
ax[2].set_yticks([])
ax[2].set_xlabel("µs after the first event")
ax[2].set_title(f"One race: {e['side']} {e['price']:.2f} cleared ({len(e['events'])} events)")
ax[2].grid(alpha=0.3, axis="x")
fig.suptitle(f"Latency races in ES — {len(S['days'])} days, {S['hours']:.0f} h; a race = a best level cleared after "
             "≥ 2 separate events (≥ 1 trade) hit it within the window", fontsize=11)
fig.tight_layout()
out = ROOT / "docs/latency_races.png"
fig.savefig(out, dpi=150)
print(out)
