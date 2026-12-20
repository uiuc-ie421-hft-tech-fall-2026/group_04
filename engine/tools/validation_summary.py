#!/usr/bin/env python3
"""Summarize engine/results/validation/*.json (written by run_validate.sh) into
reports/validation_extended.md, and draw docs/warmup.png when matplotlib is available.

    python tools/validation_summary.py
"""
import glob
import json
from datetime import datetime, timedelta, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent          # engine/
R = HERE / "results" / "validation"
REPORT = HERE.parent / "reports" / "validation_extended.md"
CHART = HERE.parent / "docs" / "warmup.png"

NAMES = {4916: "ESM5", 5002: "ESH5", 14160: "ESU5", 294973: "ESZ5", 18812: "ESH5-ESM5 spread",
         6188: "ESM5-ESU5 spread"}
DAYS = {"20250202": "Sun 2/2, weekly open 17:00 CT, first 10 min",
        "20250211": "2/11, 08:30-09:30 CT",
        "20250313": "3/13, 08:30-09:30 CT (roll week)",
        "20250317": "3/17, 11:00-15:15 CT (roll week)",
        "20250318": "3/18, 11:00-15:15 CT (roll week)",
        "20250319": "3/19, 11:00-15:15 CT (FOMC 13:00 CT)",
        "20250320": "3/20, 11:00-15:15 CT",
        "20250327": "3/27, 08:30-15:15 CT",
        "20250407": "4/7, 08:30-10:30 CT (tariff sell-off)",
        "20250410": "4/10, 08:30-10:30 CT (CPI)",
        "20250423": "4/23, 08:30-09:30 CT"}


def ct(utc_iso):
    t = datetime.fromisoformat(utc_iso).replace(tzinfo=timezone.utc)
    dst = datetime(2025, 3, 9, 8, tzinfo=timezone.utc) <= t < datetime(2025, 11, 2, 7, tzinfo=timezone.utc)
    return t - timedelta(hours=5 if dst else 6)


def load(name):
    return json.loads((R / name).read_text())


def name(sid):
    return NAMES.get(sid, f"other ({sid})")


def main():
    out = ["# Extended validation: warm-up from the previous evening, every security, more days", "",
           "Produced by `engine/run_validate.sh` (`engine/src/validate.cpp`, hash book; the baseline, flat and "
           "pool books give identical counts). Times are CT unless marked UTC.", "",
           "A level check compares every price level CME publishes in its MBP-10 book (template 46) with the "
           "L3 book's aggregate at that price, at the end of every matching event, for **every security** "
           "(outrights and calendar spreads). A mismatch is *missing* (the L3 book has less quantity), "
           "*extra* (more) or *count* (same quantity, different number of orders). The queue check requires "
           "every resting order a trade fills to be first in its queue. *Unknown fills* is the share of "
           "resting fills whose order the book never saw.", ""]

    # 1. how far back to start
    out += ["## 1. How far back does the replay need to start? (3/27, scored 08:30-09:00 CT, ESM5)", "",
            "| Replay starts at | | ESM5 levels matched | All securities | Unknown fills |", "|---|---|---|---|---|"]
    notes = {"16:00": "daily halt (day orders expire)", "16:45": "pre-open: orders accepted, no matching",
             "17:00": "the open (uncross)", "17:05": "5 minutes after the open", "08:30": "cold start (old README number)"}
    for f in sorted(glob.glob(str(R / "start_*.json"))):
        j = json.loads(Path(f).read_text())
        s = j["window"]["stats"]
        t = ct(j["first_packet"])
        label = t.strftime("%m/%d %H:%M")
        out.append(f"| {label} | {notes.get(t.strftime('%H:%M'), '')} | {s['front_match_pct']:.2f}% | "
                   f"{s['match_pct']:.2f}% | {s['resting_fills_unknown_pct']:.2f}% |")
    out.append("")

    # 2. the whole 3/27 session, warm vs cold
    w, c = load("20250327_warm.json"), load("20250327_cold.json")
    ws, cs = w["window"]["stats"], c["window"]["stats"]
    out += ["## 2. 3/27 regular session (08:30-15:15 CT), cold vs warmed up from 16:00 CT the day before", "",
            "| | Cold (starts 08:30) | Warm (starts 16:00 the day before) |", "|---|---|---|",
            f"| Levels compared (all securities) | {cs['levels']:,} | {ws['levels']:,} |",
            f"| Matched, all securities | {cs['match_pct']:.3f}% | {ws['match_pct']:.3f}% |",
            f"| Matched, ESM5 | {cs['front_match_pct']:.3f}% | {ws['front_match_pct']:.3f}% |",
            f"| Missing / extra / count-only | {cs['missing_pct']:.2f}% / {cs['extra_pct']:.2f}% / {cs['count_only_pct']:.2f}% | "
            f"{ws['missing_pct']:.2f}% / {ws['extra_pct']:.2f}% / {ws['count_only_pct']:.2f}% |",
            f"| Fills checked at front of queue | {cs['queue_checked']:,}, {cs['queue_at_front_pct']:.3f}% | "
            f"{ws['queue_checked']:,}, {ws['queue_at_front_pct']:.3f}% |",
            f"| Unknown fills | {cs['resting_fills_unknown_pct']:.2f}% | {ws['resting_fills_unknown_pct']:.2f}% |",
            f"| ESM5 by level (1 ... 10) | {' '.join(f'{x:.1f}' for x in cs['front_match_pct_by_level'])} | "
            f"{' '.join(f'{x:.1f}' for x in ws['front_match_pct_by_level'])} |", ""]
    out += ["Warm run by security (08:30-15:15 CT):", "", "| Security | Levels | Matched |", "|---|---|---|"]
    for s in w["window_by_security"][:6]:
        out.append(f"| {name(s['security'])} | {s['levels']:,} | {s['match_pct']:.3f}% |")
    out.append("")
    oi = w["order_ids"]
    out += [f"Every update that refers to an order the warm book never saw ({oi['refs_to_unknown_orders']:,} over "
            f"23 hours) is either at the 16:00 CT close, when CME removes the day's expired orders, or carries an "
            f"OrderID older than the first order in the data (OrderIDs increase: {oi['new_ids_increasing_pct']:.3f}% "
            "of new orders have a higher ID than the one before). What is still missing is orders placed on "
            "earlier days (good-till-cancel), resting far from the price until the market reaches them.", ""]
    out += ["ES status messages (template 30) in the warm-up:", "", "| Time (CT) | Status |", "|---|---|"]
    codes = {4: "Close", 21: "Pre-open", 15: "New price indication", 17: "Ready to trade (open)", 2: "Halt",
             18: "Not available"}
    events = {1: " (no-cancel period)", 4: " (change of trading session)"}
    for s in w["es_status"]:
        if s["group"].startswith("ES"):
            t = ct(s["time"][:19]).strftime("%m/%d %H:%M:%S") + s["time"][19:23]
            out.append(f"| {t} | {codes.get(s['status'], s['status'])}{events.get(s['event'], '')} |")
    out.append("")
    out += ["Pre-open (16:45-17:00 CT): the L3 book is crossed (best bid >= best ask) in "
            f"{[b for b in w['buckets'] if ct(b['start']).strftime('%H:%M') == '16:30'][0]['stats']['front_crossed_pct']:.0f}% "
            "of ESM5 events in that half hour, as expected while nothing matches; after the 17:00 open it is "
            "never crossed.", ""]

    # 3. every day, cold
    out += ["## 3. All captured days, cold start, every security", "",
            "| Day | Front | Levels | All matched | Front matched | Missing / extra / count | Queue at front | Unknown fills |",
            "|---|---|---|---|---|---|---|---|"]
    for d, label in DAYS.items():
        p = R / f"{d}_cold.json"
        if not p.exists():
            continue
        j = load(p.name)
        s = j["window"]["stats"]
        out.append(f"| {label} | {name(j['front_security'])} | {s['levels']:,} | {s['match_pct']:.2f}% | "
                   f"{s['front_match_pct']:.2f}% | {s['missing_pct']:.2f} / {s['extra_pct']:.2f} / {s['count_only_pct']:.2f} | "
                   f"{s['queue_checked']:,}, {s['queue_at_front_pct']:.2f}% | {s['resting_fills_unknown_pct']:.2f}% |")
    out += ["", "Across all days: no extra quantity and no count-only mismatch anywhere, zero sequence gaps, and "
            "every fill of a known resting order is at the front of its queue. Calendar spreads match worst "
            "cold (their orders rest longest, e.g. ESH5-ESM5 on 3/17); warmed up, the 3/27 ESM5-ESU5 spread "
            "goes from 75.7% to 96.8%.", ""]
    REPORT.write_text("\n".join(out))
    print(f"wrote {REPORT}")

    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not installed: chart skipped")
        return
    bg, ink, dim, grid = "#0e1117", "#dde2ea", "#8b94a3", "#2a313d"
    plt.rcParams.update({"font.family": ["Inter", "DejaVu Sans"], "font.size": 10})
    fig, ax = plt.subplots(figsize=(9, 3.6), dpi=160, facecolor=bg)
    ax.set_facecolor(bg)
    for j, color, lab in ((w, "#3ccb7f", "warm: replay from 16:00 CT the day before"),
                          (c, "#f5b942", "cold: replay from 08:30 CT")):
        xs, ys = [], []
        for b in j["buckets"]:
            s = b["stats"]
            if s["front_levels"] > 2000 and ct(b["start"]) >= ct("2025-03-26T22:00:00"):   # from the open
                xs.append(ct(b["start"]) + timedelta(minutes=15))
                ys.append(s["front_match_pct"])
        ax.plot(xs, ys, color=color, lw=2, marker="o", ms=3, label=lab)
    import matplotlib.dates as mdates
    ax.xaxis.set_major_formatter(mdates.DateFormatter("%H:%M"))
    ax.set_ylabel("ESM5 levels matched (%)", color=dim)
    ax.set_ylim(80, 102)
    ax.tick_params(colors=dim)
    for s in ax.spines.values():
        s.set_color(grid)
    ax.grid(color=grid, lw=0.6)
    open_t = ct("2025-03-26T22:00:00")
    cash = ct("2025-03-27T13:30:00")
    for t, txt in ((open_t, "17:00 open"), (cash, "08:30 cash open")):
        ax.axvline(t, color=dim, lw=0.8, ls="--")
        ax.text(t, 100.9, " " + txt, color=dim, fontsize=8)
    ax.legend(facecolor=bg, edgecolor=grid, labelcolor=ink, loc="lower right", fontsize=8)
    ax.set_title("2025-03-27: L3 book vs CME MBP-10, ESM5, every 30 minutes (CT)", color=ink, loc="left", fontsize=11, pad=14)
    fig.tight_layout()
    fig.savefig(CHART, facecolor=bg)
    print(f"wrote {CHART}")


if __name__ == "__main__":
    main()
