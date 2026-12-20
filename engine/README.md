# TickScope engine (C++)

C++20, header-only core, no external libraries.

| File | Role |
|---|---|
| `include/tickscope/mdp3.hpp` | MDP 3.0 / SBE decoding (schema v13): `frame_packet` (stage 2) and `decode_frames` (stage 3) for templates 46 and 47 |
| `include/tickscope/book_baseline.hpp` | **Baseline L3 book**, the standard design: `std::unordered_map` orders, `std::map` price levels, `std::list` queues, default allocator |
| `include/tickscope/book_flat.hpp` | **Optimization 1** (`flat`): price levels in a flat array indexed by tick; everything else as in the baseline |
| `include/tickscope/book_pool.hpp` | **Optimization 2** (`pool`): + orders in one contiguous pool with intrusive level queues (no per-order heap allocation). **Optimization 3** (`hash`): + open-addressing OrderID index instead of `std::unordered_map` |
| `include/tickscope/pipeline.hpp` | Shared by replay and live: capture loading, per-day ID remapping, tick derivation, strategy stub and outbound order |
| `include/tickscope/live_shm.hpp` | Shared-memory layout between the live engine and the viewer (seqlocked snapshots, trade ring, control atomics) |
| `include/tickscope/mbp10.hpp` | CME's MBP-10 rebuilt from template 46, for validation only |
| `include/tickscope/clock.hpp` | Timestamps: `mach_absolute_time` on macOS, `rdtsc` on x86-64; resolution, per-read overhead and monotonicity checked at start (replay refuses to run on a bad clock) |
| `src/replay.cpp` | Loads captures into memory, replays them (back to back or at recorded pace), times 7 stages per packet, optional validation |
| `src/live.cpp` | Live engine: replays one day at a chosen pace through the same 7 stages and publishes book, trades and latency to shared memory |
| `viewer/viewer.cpp` | Viewer (Dear ImGui + ImPlot): L3 ladder with every order, top of book and trades, depth, live latency; controls pace, pause, day, book |
| `run_live.sh` | Build engine and viewer, start both (the demo) |
| `third_party/` | ImGui, ImPlot, GLFW, stb_image_write, for the viewer only (see `third_party/README.md`) |
| `tools/prep_slim.py` | Decompresses `.slim.zst` slices to `.slim` |
| `tools/summarize.py` | Median-of-runs comparison table → `results/summary.md` |
| `tools/stress_summary.py` | Latency-vs-load tables from stress runs → `results/stress_summary.md` |
| `run_stress.sh` | Stress test: 2025-04-07 open alone and three days merged, replayed at x10 … x3000 and back to back |
| `run_bench.sh` | Prepare, build, validate every book, time 5 interleaved runs each + one paced run (x20) |
| `src/validate.cpp` | Long validation runs: warm-up from the previous evening, every security, 10/30/60-min buckets, missing / extra / count-only mismatches, queue order, fills of unknown orders, ES status changes |
| `run_validate.sh` | Warm-up start-point study on 2025-03-27, the whole session warm vs cold, then every captured day → `results/validation/`, `../reports/validation_extended.md` |
| `tools/validation_summary.py` | Tables and the warm-up chart from `results/validation/*.json` |
| `include/tickscope/net.hpp` | UDP sockets and the clock shared with the kernel: `SO_TIMESTAMP_MONOTONIC` (macOS) / `SO_TIMESTAMPNS` (Linux) receive timestamps |
| `src/net_send.cpp` | Plays captures onto the network as UDP multicast (loopback, TTL 0) at recorded pace or faster; appends the send time to each datagram |
| `src/net_recv.cpp` | The engine fed from a socket (spin or blocking receive): send→kernel, kernel→engine, stages 2–7, kernel→out; lost datagrams from sequence gaps |
| `include/tickscope/rt.hpp` | #10 scheduling settings: QoS user-interactive, macOS real-time time-constraint policy; Linux nice, SCHED_FIFO, mlockall, core pinning |
| `src/jitter.cpp` | #10 OS noise on one thread: gaps in a busy loop, lateness of a 1 ms wake-up |
| `run_jitter.sh` | #10: jitter and net_recv at recorded pace under each setting → `results/jitter/summary.md` |
| `run_net.sh` | #9: recorded pace and faster, spin vs blocking, large vs small socket buffer → `results/net/summary.md` |

## Run
```
bash engine/run_bench.sh     # from the repository root; data in data.nosync/ (see top-level README)
```
Takes about 8 minutes (each paced run is 90 s).

## Live demo
```
bash engine/run_live.sh            # optional: --book baseline|flat|pool|hash
```
Two processes: `build/live` replays a day and publishes to shared memory (`/tickscope.live`);
`build/viewer` draws it. The engine never waits for the viewer (seqlocked snapshots, a trade ring,
command atomics polled between packets), so opening or closing the viewer does not change the
engine's path. Building the book snapshot (top 15 levels, up to 64 orders each) runs in the engine
thread at most every 16 ms and is reported separately as "snapshot publish"; it is not part of the 7
stages. Switching the book implementation in the viewer rebuilds the new book up to the current
packet, then continues, so the same moment can be watched with each implementation.

![viewer](../docs/viewer.png)

## Stress test
`run_stress.sh` (about 6 minutes) answers "how much load before latency blows up":
- **One day**: 2025-04-07 08:30–08:40 CT, the heaviest day in the data (1,713 packets/s on average).
- **Three days merged**: the 03-27, 04-07 and 04-10 opens interleaved by time since their own open
  (`--merge`; IDs remapped per day so the books stay separate), about 3x the heaviest real day.
- Each is replayed at x10, x30, x100, x300, x1000, x3000 its recorded pace and back to back.
  Total latency is measured from the moment a packet is due, so it includes queueing.
  The knee is where p99 jumps from nanoseconds to micro/milliseconds.

## The 7 stages (per packet, timestamps T0..T7)
| # | Stage | From → to |
|---|---|---|
| 1 | queue | packet due (paced) or loop start → processing starts |
| 2 | parse | packet header, sequence check, message framing |
| 3 | decode | message bodies → order / level events |
| 4 | apply | order events into the L3 book |
| 5 | top of book | best bid / ask of every security the packet touched |
| 6 | strategy | decision on the front month (stub: 4x size imbalance) |
| 7 | out | encode the order, publish the top-of-book snapshot (seqlock) |

## Measurement notes
- Every timestamp read costs the clock overhead reported in each result file; it is included in every stage.
- Apple Silicon's timer (`mach_absolute_time`) ticks every 41.67 ns, so per-packet percentiles on the Mac are multiples of
  41.67 ns. Means over 1.6 M packets are still accurate (rounding errors average out).
  x86-64 Linux (`rdtsc`, < 1 ns) is used for fine per-packet distributions (system-tuning step).
- Back-to-back replay keeps caches warm; recorded-pace replay (`--speed`) is closer to live
  conditions and also measures queueing during bursts.

## Correctness
Every book version must reproduce the Python reference (`book_py/l3book.py`) on 2025-03-27
08:30–09:00 CT: 1,479,613 events, 12,945,176 levels compared, 11,398,635 matched (88.053%).
All four versions (baseline, flat, pool, hash) do.

**Queue order.** CME matches ES first-in, first-out, and publishes each order's priority
(`MDOrderPriority`). The books keep every price level's queue in priority order:
- new order: placed by its priority (normally the back);
- change at the same price with the same priority (a quantity reduction, e.g. a partial fill): keeps its place;
- change of price, or a new priority (e.g. a quantity increase): leaves its place and is re-queued.

Validation checks this against the trades: every resting order a trade (template 48) fills must be at
the front of its queue, after skipping orders filled earlier in the same trade. Orders "ahead" are judged
at the end of the match event, because the feed sends the trade first and the event's other book changes
(e.g. a cancel the engine processed just before the match) only after it.
Result on 2025-03-27 08:30–09:00 CT: **136,964 fills checked, 100.000% at the front of the queue**.
The earlier rule (every change moves to the back) scored 94.85%.

**Warm-up and more days** (`run_validate.sh`, details in `../reports/validation_extended.md`).
Replaying from 16:00 CT the day before (daily halt, 16:45 pre-open, 17:00 open) raises ESM5 on
2025-03-27 08:30–09:00 from 88.05% to 98.12%, and the whole session from 96.75% to 99.02%. Starting at
17:00 instead of 16:45 loses 0.3 points (orders entered in pre-open), at 17:05 another 3.6 points
(orders placed right after the open that rest all night). Every security, nine days: no extra quantity
and no count-only mismatch anywhere, no sequence gaps, every fill of a known resting order at the front
of its queue. What remains is orders from earlier days (good-till-cancel) resting away from the price.

## Notes from development
- The first Mac run read the ARM generic timer (`cntvct_el0`) directly and got non-monotonic values,
  which made every timing meaningless. macOS now uses `mach_absolute_time`, and every run checks the
  clock (1 M back-to-back reads, no backward steps allowed) before timing.
- The open-addressing table starts at 4,096 slots and doubles at 50% load. Starting at 65,536 slots
  made p99 apply latency worse (about 740 ns vs 270 ns on a Linux test machine): the larger table no longer
  fits in cache, so lookups miss even though the load factor is lower.
