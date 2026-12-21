# TickScope

A low-latency L3 (market-by-order) order book for CME E-mini S&P 500 futures (ES), built
from raw exchange packets, validated against the exchange's own book, and optimized step by
step with every step measured. Course project for IE 421 (High-Frequency Trading Technology), UIUC.

```
captured UDP packets ──► MDP 3.0 / SBE decode ──► L3 order book ──► top of book ──► strategy ──► order + snapshot out
 (CME Globex, channel 310)   templates 46, 47        every order       best bid/ask    stub         seqlock
```

## Status

| Step | State |
|---|---|
| 1. MDP 3.0 decoder | Python reference done; C++ decoder for the book templates done |
| 2. L3 book + validation vs CME MBP-10 | Done (Python and C++, identical results); warm-up from the previous evening, every security, nine days |
| 3. Replay + 7-stage latency instrumentation | Done (back to back, recorded pace, stress) |
| 4. Code-level optimization (Mac) | 3 optimizations done, more planned |
| 5. Network receive + system jitter (macOS) | Done: UDP multicast feed, kernel timestamps, scheduling settings (`reports/network_jitter.md`) |
| 5b. Same measurements on Linux | Done on the course VM without root (pinning only; `reports/network_jitter.md`) |
| 6. Live viewer (shared memory) | Done: engine + viewer over shared memory (`engine/run_live.sh`) |
| 7. Report | Done (`final/TickScope_Report.pdf`, `final/TickScope_Presentation.pptx`) |

## Data

CME Globex packet captures (2025-02-01 to 2025-04-30, provided through the course) are **not**
in this repository. `tools/fetch_es.py` streams selected 10-minute files and keeps only
channel 310 (ES) as `.slim.zst` slices (`u64 ts_ns | u32 dst_ip | u16 dst_port | u16 len | payload`)
under `data.nosync/`, which git ignores. The CME schema files are also not included; see
`schema/README.md`.

Facts that shape the design:
- The captures hold the incremental feed only (no snapshots, no instrument definitions), so the
  book starts empty and orders resting before the capture start are unknown until they change.
- Tick sizes are therefore derived from the prices (gcd per security) instead of template 54.
- ES front month on 2025-03-27 is SecurityID 4916 (ESM5). Prices are `mantissa / 1e11`.

## Layout

| Path | Contents |
|---|---|
| `decoder_py/` | Python SBE decoder (`mdp3.py`), capture readers, Parquet export, packet inspector |
| `book_py/l3book.py` | Python reference L3 book and MBP-10 validation |
| `engine/` | C++20 engine: decoder, four book versions, replay with 7-stage timing, benchmarks, stress test (see `engine/README.md`) |
| `tools/fetch_es.py`, `fetch_es.command` | Pull capture slices from Box with rclone |
| `reports/` | Data structure report and L3 validation report |
| `engine/results/` | Raw benchmark and stress results (JSON) and summary tables |
| `web/` | Interactive results console (`console.html`) |
| `final/` | Final report (`TickScope_Report.pdf`), presentation (`TickScope_Presentation.pptx`), and peer evaluations |

## Correctness

At the end of every matching event, each price level CME publishes in its MBP-10 book
(template 46) is compared with the L3 book's aggregate at that price (quantity and order count).
2025-03-27 08:30–09:00 CT, ESM5: 12,945,176 levels compared, 88.053% exact. Every mismatch is
missing quantity from orders resting before the capture began (never extra quantity); in
08:44–08:53, when the visible range contains only orders seen in the capture, the match is 100.0%
at all ten levels. The Python reference and all four C++ book versions produce identical counts.

**Warm-up from the previous evening.** Replaying from 16:00 CT the day before (the daily halt, the
16:45 pre-open where orders are accepted but not matched, and the 17:00 open) fills in the orders
resting before 08:30: ESM5 on 08:30–09:00 goes from 88.05% to 98.12%, and the whole 3/27 session
(117 M levels, every security) from 97.07% to 99.13%. The rest is orders from earlier days
(good-till-cancel) resting away from the price; every update to an order the book never saw is either
the 16:00 expiry of the day's orders or carries an OrderID older than the data. Over nine captured days
and every security (outrights and calendar spreads) there is no extra quantity, no count-only mismatch
and no sequence gap. Details: `reports/validation_extended.md`.

![Warm-up](docs/warmup.png)

Queue order is checked against the trades: every resting order a trade fills must be first in its
queue. With queues ordered by CME's `MDOrderPriority` (a quantity reduction keeps its place, a price
change or quantity increase goes to the back), 136,964 of 136,964 fills are at the front (100%); over all nine days and every security,
4.4 M of 4.4 M.

![TickScope viewer](docs/viewer.png)

## Results so far (MacBook Pro, Apple Silicon, clang -O2)

Back-to-back replay of 2025-03-27 08:30–09:00 CT (1.6 M packets), median of 5 runs:

| Book version | What changed | Apply mean | Total mean | Total p99 | Total p99.9 | Packets/s |
|---|---|---|---|---|---|---|
| baseline | `std::map` levels, `std::unordered_map` orders, `std::list` queues | 59.5 ns | 101 ns | 417 ns | 1208 ns | 8.99 M |
| flat | price levels in a flat array indexed by tick | 43.0 | 84 | 292 | 875 | 10.73 M |
| pool | + order pool with intrusive queues (no per-order allocation) | 35.5 | 76 | 250 | 750 | 11.74 M |
| hash | + open-addressing OrderID index | **20.1** | **60** | **208** | **542** | **14.36 M** |

At recorded pace (x20) the book update is 3–4x slower than back to back (caches go cold
between packets): baseline 214 ns mean / 1708 ns p99, hash 73 ns / 458 ns.

Stress test (`engine/run_stress.sh`): the 2025-04-07 open, the heaviest day, replayed up to
x3000 its recorded pace, and three days merged (about 3x that load):

| Scenario | Speed | Offered avg | Baseline p99 | Hash p99 |
|---|---|---|---|---|
| 1 day | x300 | 514 k pkt/s | 10.7 µs | 5.3 µs |
| 1 day | x1000 | 1.71 M | 40.6 µs | 18.9 µs |
| 1 day | x3000 | 5.14 M | 410 µs | 127 µs |
| 3 days merged | x1000 | 3.94 M | 769 µs | 244 µs |
| 3 days merged | x3000 | 11.8 M | 120 ms (saturated) | 7.3 ms |

Back-to-back capacity drops from 8.7 M to 5.7 M packets/s for the baseline when three books are
live, but only from 12.8 M to 11.8 M for the hash version: its smaller working set stays in cache.
Timer: `mach_absolute_time` (41.67 ns ticks, so per-packet percentiles are multiples of 41.67 ns;
means are accurate). Full tables: `engine/results/summary.md`, `engine/results/stress_summary.md`.

## Network receive and jitter (macOS, Apple M4 Pro)

The captured packets are replayed as UDP multicast on loopback and the engine reads them from a
socket; the kernel's receive timestamp shares a clock with the sender and the engine. At recorded
pace the engine (stages 2–7) is 0.25 µs of a ~21 µs mean kernel→out: the operating system now
dominates. macOS loopback tops out near 125–130 k packets/s and then drops 0.9–4.4% of packets
before they reach the socket. Blocking receive with the macOS real-time thread policy is the best
setup: kernel→out p99 83 µs vs 559 µs for the default spinning receiver; the real-time policy cuts
timer wake-up lateness from 214 to 9 µs (median) but throttles a thread that spins.
Details: `reports/network_jitter.md`.

## Linux (course VM, AMD EPYC Milan, no root)

`engine/run_linux.sh` repeats every measurement on Linux. The four books give identical output and
rank the same (hash: 217 ns vs 314 ns per packet, 4.0 M vs 2.9 M packets/s; the VM is ~3.5x slower
than the Mac). The network path is much faster than on macOS: a spinning receiver gets each packet
3.5 µs after the kernel (13 µs on the Mac), p99 18 µs, and loopback carries ~240 k packets/s without
loss. Spinning beats blocking here (p99 18 vs 136 µs), the opposite of the Mac. Without root the
only tuning possible is pinning, which does not reduce the hypervisor's interruptions (1.75% of a
spinning thread's time) and makes a blocking receiver slower (median 7 → 39 µs). Summaries:
`engine/results/linux/`.

## Research: what speed is worth, and latency races

- **Latency → P&L** (`reports/latency_value.md`, `engine/run_latency.sh`): the same strategies replayed in
  exchange time at reaction latencies from 0 to 100 ms on 10 days of ES. The value of speed sits between
  ~30 µs and ~1 ms (a taker keeps 80% of its fills at 100 µs and 57% at 1 ms; below 10 µs nothing
  changes), so the network/OS tail matters more than the book's nanoseconds. Speed scales an edge but
  does not create one, and following a sweep too fast pays the wide spread.
- **Latency races** (`reports/latency_races.md`, `engine/run_races.sh`): best levels cleared after
  several participants hit them within 100 µs carry 25% of ES volume; the second racer is within 20 µs
  of the first in 55% of races and within 1 µs in 16%; races per minute rise 5.6x at the FOMC
  statement.

## Running

```
# C++ benchmarks (needs data.nosync/raw/20250327/ch310_13{30,40,50}00.slim.zst)
bash engine/run_bench.sh      # validate all book versions, 5 timed runs each, paced runs
bash engine/run_stress.sh     # latency vs offered load
bash engine/run_live.sh       # live demo: engine + viewer
bash tools/fetch_warmup.command  # copy 3/26 16:00 - 3/27 09:00 CT from the iCloud archive (track A)
bash engine/run_validate.sh   # warm-up study, every security, every captured day
bash engine/run_net.sh        # #9: UDP multicast feed, spin vs blocking, pace up to max
bash engine/run_jitter.sh     # #10: OS jitter and scheduling settings
bash engine/run_latency.sh    # research 2: latency -> P&L on every captured day
bash engine/run_races.sh      # research 3: latency races
CPU=100 bash engine/run_linux.sh  # #10b: everything above on a Linux machine, no root needed

# Python reference
python book_py/l3book.py data.nosync/raw/20250327/ch310_133000.slim.zst --out out/ --security 4916
python decoder_py/inspect_mdp3.py data.nosync/raw/20250327/ch310_133000.slim.zst -n 5
```
Python needs `zstandard` (and `pyarrow` for the Parquet export).

## Next

- More code-level work: direct-indexed security table, fused decode/apply, hot/cold order layout,
  `-O3 -march=native`, LTO/PGO, cache warming between packets.
- Two threads (feed handler → book) over a lock-free SPSC queue.
- Linux tuning that needs root (core isolation, `SCHED_FIFO`, busy polling, kernel bypass) on bare metal.

## License

Code: MIT (see `LICENSE`). CME market data and CME schema files are not part of this repository
and are not covered by this license.
