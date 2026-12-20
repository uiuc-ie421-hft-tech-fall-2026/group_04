#!/usr/bin/env python3
"""Tables of run_races.sh: results/races/<day>.json -> results/races/summary.{md,json}"""
import json
from datetime import datetime, timezone, timedelta
from pathlib import Path

R = Path(__file__).resolve().parent.parent / "results" / "races"
TICK_USD = 12.50


def ct(utc_s):   # Central time; CME data here spans the March DST change
    t = datetime.fromtimestamp(utc_s, timezone.utc)
    off = -5 if t >= datetime(2025, 3, 9, 8, tzinfo=timezone.utc) else -6
    return t + timedelta(hours=off)


def main():
    days = [json.loads(p.read_text()) for p in sorted(R.glob("2*.json"))]
    bins = days[0]["bins_us"]
    W = [w["window_us"] for w in days[0]["windows"]]
    tot = {"hours": 0, "volume": 0, "clears": 0, "value1s": 0.0, "value10ms": 0.0}
    agg = [{k: 0 for k in ("races", "take_events", "cancel_events", "races_with_cancel", "races_multi_take", "take_qty")}
           | {"dur_hist": [0] * len(bins), "gap_hist": [0] * len(bins), "dur_w": 0.0, "gap_w": 0.0} for _ in W]
    per_day, tod = [], {}
    for j in days:
        tot["hours"] += j["hours"]; tot["volume"] += j["volume"]; tot["clears"] += j["level_clears"]
        tot["value1s"] += j["value_ticks_1s"]; tot["value10ms"] += j["value_ticks_10ms"]
        for a, w in zip(agg, j["windows"]):
            for k in ("races", "take_events", "cancel_events", "races_with_cancel", "races_multi_take", "take_qty"):
                a[k] += w[k]
            a["dur_hist"] = [x + y for x, y in zip(a["dur_hist"], w["duration_hist"])]
            a["gap_hist"] = [x + y for x, y in zip(a["gap_hist"], w["gap12_hist"])]
            a["dur_w"] += w["duration_us"]["mean"] * w["races"]; a["gap_w"] += w["gap12_us"]["mean"] * w["races"]
        w1 = j["windows"][1]
        per_day.append({"day": j["day"], "hours": j["hours"], "volume": j["volume"], "races": w1["races"],
                        "races_per_hour": w1["races"] / j["hours"], "race_volume_share": w1["take_qty"] / j["volume"],
                        "clears_in_races": w1["races"] / j["level_clears"], "duration_p50_us": w1["duration_us"]["p50"],
                        "gap12_p50_us": w1["gap12_us"]["p50"], "value_usd_per_hour": j["value_ticks_1s"] * TICK_USD / j["hours"]})
        for b in j["buckets"]:
            t = ct(b["start_utc_s"])
            key = t.strftime("%H:%M")
            d = tod.setdefault(key, {"races": 0, "volume": 0, "race_volume": 0, "minutes": 0})
            d["races"] += b["races"]; d["volume"] += b["volume"]; d["race_volume"] += b["race_volume"]; d["minutes"] += 10
    rows = []
    for w, a in zip(W, agg):
        n = a["races"] or 1
        rows.append({"window_us": w, "races": a["races"], "races_per_hour": a["races"] / tot["hours"],
                     "clears_in_races": a["races"] / tot["clears"], "race_volume_share": a["take_qty"] / tot["volume"],
                     "multi_take_share": a["races_multi_take"] / n, "with_cancel_share": a["races_with_cancel"] / n,
                     "events_per_race": (a["take_events"] + a["cancel_events"]) / n,
                     "duration_mean_us": a["dur_w"] / n, "gap12_mean_us": a["gap_w"] / n,
                     "duration_hist": a["dur_hist"], "gap12_hist": a["gap_hist"]})
    out = {"bins_us": bins, "hours": tot["hours"], "volume": tot["volume"], "level_clears": tot["clears"],
           "value_ticks_1s": tot["value1s"], "value_ticks_10ms": tot["value10ms"], "windows": rows, "days": per_day,
           "time_of_day_ct": dict(sorted(tod.items()))}
    (R / "summary.json").write_text(json.dumps(out, indent=1))

    m = rows[1]
    md = ["# Latency races in ES (research question 3)", "",
          f"{len(days)} days, {tot['hours']:.1f} hours, {tot['volume']:,} front-month contracts traded, "
          f"{tot['clears']:,} best-price levels cleared. A race: a best level that disappears after >= 2 separate "
          "matching events removed liquidity from it within the window, at least one a trade.", "",
          "| Window | Races / h | Share of level clears | Share of volume | >= 2 takers | Taker vs canceller | Events / race | Mean duration | Mean 1st→2nd gap |",
          "|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        md.append(f"| {r['window_us']} µs | {r['races_per_hour']:,.0f} | {r['clears_in_races'] * 100:.1f}% | "
                  f"{r['race_volume_share'] * 100:.1f}% | {r['multi_take_share'] * 100:.1f}% | {r['with_cancel_share'] * 100:.1f}% | "
                  f"{r['events_per_race']:.1f} | {r['duration_mean_us']:.0f} µs | {r['gap12_mean_us']:.0f} µs |")
    md += ["", "Distribution (500 µs window): duration and first→second gap, races per bin", "",
           "| µs | " + " | ".join(f"{bins[i]:g}–{bins[i + 1]:g}" for i in range(len(bins) - 1)) + " |",
           "|---|" + "---|" * (len(bins) - 1),
           "| duration | " + " | ".join(f"{x:,}" for x in m["duration_hist"][:-1]) + " |",
           "| 1st→2nd gap | " + " | ".join(f"{x:,}" for x in m["gap12_hist"][:-1]) + " |", "",
           f"Value at stake (500 µs races): side x (mid after - price) x contracts taken = {tot['value1s']:,.0f} ticks at 1 s "
           f"(${tot['value1s'] * TICK_USD / tot['hours']:,.0f} per hour), {tot['value10ms']:,.0f} ticks at 10 ms.", "",
           "| Day | Hours | Volume | Races / h | Share of volume | Share of clears | Duration p50 | Gap p50 | Value / h (1 s) |",
           "|---|---|---|---|---|---|---|---|---|"]
    for d in per_day:
        md.append(f"| {d['day']} | {d['hours']:.1f} | {d['volume']:,} | {d['races_per_hour']:,.0f} | {d['race_volume_share'] * 100:.1f}% | "
                  f"{d['clears_in_races'] * 100:.1f}% | {d['duration_p50_us']:.0f} µs | {d['gap12_p50_us']:.0f} µs | ${d['value_usd_per_hour']:,.0f} |")
    md += ["", "Time of day (Central time, all days pooled, 500 µs window)", "",
           "| CT | Minutes of data | Races / min | Share of volume in races |", "|---|---|---|---|"]
    for k, d in sorted(tod.items()):
        if d["volume"]:
            md.append(f"| {k} | {d['minutes']} | {d['races'] / d['minutes']:.1f} | {d['race_volume'] / d['volume'] * 100:.1f}% |")
    (R / "summary.md").write_text("\n".join(md) + "\n")
    print("\n".join(md[:12]))


if __name__ == "__main__":
    main()
