#!/usr/bin/env python3
"""Tables of run_latency.sh: results/latency/<day>.json -> results/latency/summary.{md,json}

Pools every day: per strategy and latency, fills per hour, spread and markout per fill (ticks),
P&L per hour at the 1 s markout (ticks and USD for one ES contract, $12.50 per tick, no fees),
and the cost of latency relative to the fastest copy."""
import json
from collections import defaultdict
from pathlib import Path

R = Path(__file__).resolve().parent.parent / "results" / "latency"
TICK_USD = 12.50
H = ("100ms", "1s", "10s")


def fmt_lat(ns):
    if ns == 0:
        return "0"
    if ns < 1_000_000:
        return f"{ns // 1000} µs"
    return f"{ns // 1_000_000} ms"


def main():
    days = sorted(p for p in R.glob("2*.json"))
    hours = 0.0
    acc = defaultdict(lambda: defaultdict(float))
    order = []
    per_day = []
    for p in days:
        j = json.loads(p.read_text())
        hours += j["hours"]
        per_day.append((j["day"], j["hours"], j["front_security"]))
        for a in j["agents"]:
            k = (a["strategy"], a["latency_ns"])
            if k not in acc:
                order.append(k)
            d = acc[k]
            for f in ("signals", "fills", "misses", "spread_ticks_sum"):
                d[f] += a[f]
            for i in range(3):
                d[f"mk{i}"] += a["markout_ticks_sum"][i]
                d[f"n{i}"] += a["markout_n"][i]
    rows = []
    for k in order:
        d = acc[k]
        fills = d["fills"]
        r = {"strategy": k[0], "latency_ns": k[1], "signals": int(d["signals"]), "fills": int(fills),
             "fill_rate": fills / d["signals"] if d["signals"] else None, "fills_per_hour": fills / hours,
             "spread_per_fill": d["spread_ticks_sum"] / fills if fills else 0.0,
             "markout_per_fill": [d[f"mk{i}"] / d[f"n{i}"] if d[f"n{i}"] else 0.0 for i in range(3)]}
        r["adverse_per_fill"] = [m - r["spread_per_fill"] for m in r["markout_per_fill"]]
        r["pnl_ticks_per_hour"] = d["mk1"] / hours
        r["pnl_usd_per_hour"] = r["pnl_ticks_per_hour"] * TICK_USD
        rows.append(r)
    best = {}
    for r in rows:
        if r["latency_ns"] == 0:
            best[r["strategy"]] = r
    for r in rows:
        b = best[r["strategy"]]
        r["cost_vs_fastest_usd_per_hour"] = b["pnl_usd_per_hour"] - r["pnl_usd_per_hour"]
    out = {"days": [{"day": d, "hours": h, "front_security": f} for d, h, f in per_day], "hours": hours,
           "tick_usd": TICK_USD, "horizons": H, "rows": rows}
    (R / "summary.json").write_text(json.dumps(out, indent=1))

    md = ["# What is speed worth? (research question 2)", "",
          f"{len(days)} days, {hours:.1f} hours of ES front-month data, every strategy at every latency. "
          "One contract per order, no fees. Ticks are ES ticks (0.25 points, $12.50). "
          "Markout = side x (mid after H - fill price): includes the spread paid or earned. "
          "Adverse = markout - spread: the price move after the fill.", "",
          "| Strategy | Latency | Fill rate | Fills / h | Spread / fill | Adverse 1 s | Markout 100 ms / 1 s / 10 s | P&L / h (1 s) | Cost vs fastest / h |",
          "|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        fr = f"{r['fill_rate'] * 100:.1f}%" if r["fill_rate"] is not None else "—"
        m = r["markout_per_fill"]
        md.append(f"| {r['strategy']} | {fmt_lat(r['latency_ns'])} | {fr} | {r['fills_per_hour']:,.0f} | "
                  f"{r['spread_per_fill']:+.3f} | {r['adverse_per_fill'][1]:+.3f} | {m[0]:+.3f} / {m[1]:+.3f} / {m[2]:+.3f} | "
                  f"${r['pnl_usd_per_hour']:+,.0f} | ${r['cost_vs_fastest_usd_per_hour']:,.0f} |")
    md += ["", "Days: " + ", ".join(f"{d} ({h:.1f} h)" for d, h, _ in per_day)]
    (R / "summary.md").write_text("\n".join(md) + "\n")
    print("\n".join(md))


if __name__ == "__main__":
    main()
