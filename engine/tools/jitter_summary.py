#!/usr/bin/env python3
"""Tables of run_jitter.sh: results/jitter/*.json -> results/jitter/summary.md"""
import json
from pathlib import Path

R = Path(__file__).resolve().parent.parent / "results" / "jitter"
SETTINGS = ("none", "qos", "rt", "pin", "pin_rt", "slack", "pin_slack")


def load(n):
    p = R / f"{n}.json"
    return json.loads(p.read_text()) if p.exists() else None


def main():
    out = ["# System jitter (#10)", "",
           "Settings (`include/tickscope/rt.hpp`), macOS: **none** = default; **qos** = QoS user-interactive; "
           "**rt** = qos + real-time time-constraint policy (200 us of every 1000 us). Linux: **pin** = thread "
           "pinned to one core; **pin_rt** = pin + nice -20, SCHED_FIFO, mlockall (the Applied column says what "
           "the system accepted); **slack** = timer slack 1 ns, no root needed (`run_slack.sh`); **pin_slack** = pin + slack. "
           "Times in microseconds.", "",
           "## Busy loop: time the thread did not run", "",
           "| Setting | Applied | Gaps > 1 us per second | Time lost | Largest gap | 10-50 / 50-100 / 100-500 / 500-1000 / >1000 us gaps |",
           "|---|---|---|---|---|---|"]
    for m in SETTINGS:
        j = load(f"spin_{m}")
        if not j:
            continue
        g = j["gaps_by_size_us"]
        out.append(f"| {m} | {j['applied']} | {j['gaps_over_1us_per_s']:,.0f} | {j['time_lost_pct']:.3f}% | {j['max_gap_us']:,.0f} | "
                   f"{g['10-50']} / {g['50-100']} / {g['100-500']} / {g['500-1000']} / {g['>1000']} |")
    out += ["", "## Sleep until a deadline every 1 ms: how late the thread wakes", "",
            "| Setting | Applied | mean | p50 | p90 | p99 | p99.9 | max |", "|---|---|---|---|---|---|---|---|"]
    for m in SETTINGS:
        j = load(f"wake_{m}")
        if not j:
            continue
        L = j["late_us"]
        out.append(f"| {m} | {j['applied']} | {L['mean']:.1f} | {L['p50']:.1f} | {L['p90']:.1f} | {L['p99']:.1f} | "
                   f"{L['p99.9']:.1f} | {L['max']:,.0f} |")
    out += ["", "## Engine fed from the network at recorded pace (08:30:00-08:31:00 CT)", "",
            "| Receive | Setting | Packets | Lost | kernel→engine p50 / p99 / p99.9 | engine p50 / p99 / p99.9 | kernel→out p50 / p99 / p99.9 |",
            "|---|---|---|---|---|---|---|"]
    for mode in ("spin", "block"):
        for m in SETTINGS:
            j = load(f"net_{mode}_{m}")
            if not j:
                continue
            L = j["latency_ns"]
            f = lambda k: " / ".join(f"{L[k][q] / 1e3:.1f}" for q in ("p50", "p99", "p99.9"))
            out.append(f"| {mode} | {m} | {j['packets']:,} | {j['lost_pct']:.3f}% | {f('0b_kernel_to_engine')} | "
                       f"{f('engine_2_to_7')} | **{f('kernel_to_out')}** |")
    (R / "summary.md").write_text("\n".join(out) + "\n")
    print("\n".join(out))


if __name__ == "__main__":
    main()
