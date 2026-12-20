#!/usr/bin/env python3
"""Table of the network-receive runs (run_net.sh): results/net/*.json -> results/net/summary.md"""
import json
import platform
from pathlib import Path

R = Path(__file__).resolve().parent.parent / "results" / "net"
ORDER = ["x1_spin", "x1_block", "x10_spin", "x10_block", "x100_spin", "x100_block", "x1000_spin", "x1000_block",
         "max_spin", "max_block", "max_spin_256k", "max_block_256k"]


def us(x):
    return f"{x / 1e3:.2f}" if x < 1e5 else f"{x / 1e3:,.0f}"


def main():
    rows = ["| Run | Receive | Sent/s | Lost | Socket buffer | send→kernel p50 / p99 | kernel→engine p50 / p99 / p99.9 | "
            "engine (stages 2–7) p50 / p99 | **kernel→out** p50 / p99 / p99.9 |",
            "|---|---|---|---|---|---|---|---|---|"]
    clock, machine = "", platform.platform()
    for name in ORDER:
        p = R / f"{name}.json"
        if not p.exists():
            continue
        j = json.loads(p.read_text())
        s = json.loads((R / f"{name}.send.json").read_text()) if (R / f"{name}.send.json").exists() else {}
        L = j["latency_ns"]
        w, k, e, o = L["0a_wire_send_to_kernel"], L["0b_kernel_to_engine"], L["engine_2_to_7"], L["kernel_to_out"]
        speed = name.split("_")[0]
        rows.append(f"| {speed} | {j['mode']} | {s.get('sent_per_second', 0):,.0f} | {j['lost_pct']:.3f}% | "
                    f"{j['rcvbuf_bytes'] // 1024:,} KB | {us(w['p50'])} / {us(w['p99'])} | "
                    f"{us(k['p50'])} / {us(k['p99'])} / {us(k['p99.9'])} | {us(e['p50'])} / {us(e['p99'])} | "
                    f"**{us(o['p50'])} / {us(o['p99'])} / {us(o['p99.9'])}** |")
        clock = j["clock"]
        machine = j.get("os") or ("macOS, Apple Silicon" if "mach" in clock["net"] else platform.platform())
    text = ["# Network receive (#9)", "",
            "2025-03-27 08:30 CT packets sent as UDP multicast on this machine (loopback, TTL 0) by `net_send`, "
            "received from a socket by `net_recv` (hash book). All times in microseconds.", "",
            f"Machine: {machine}. Clocks: net `{clock['net']}`, stages `{clock['stages']}` ({clock['stage_resolution_ns']} ns ticks).", "",
            "- **send→kernel**: `sendto()` called until the kernel queued the datagram on the receiving socket.",
            "- **kernel→engine**: from that kernel timestamp until `recvmsg()` returned it to the engine: time "
            "waiting behind earlier packets in the socket buffer, plus the spin poll or the thread wake-up, plus the "
            "system call.",
            "- **engine**: stages 2–7 (parse, decode, apply, top of book, strategy, out).",
            "- **kernel→out**: kernel→engine + engine: from the kernel holding the packet to the order and snapshot "
            "being out.", "- **x1** = recorded pace (08:30:00–08:32:00 CT); x10 … x1000 = the 10-minute file "
            "that many times faster; max = as fast as the sender can go.", ""] + rows + [""]
    (R / "summary.md").write_text("\n".join(text))
    print("\n".join(rows))
    print(f"wrote {R / 'summary.md'}")


if __name__ == "__main__":
    main()
