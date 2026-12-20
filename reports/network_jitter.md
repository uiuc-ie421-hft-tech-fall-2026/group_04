# Network receive (#9) and system jitter (#10) on macOS

Machine: MacBook Pro, Apple M4 Pro, macOS 26.3 (Darwin 25.3). Data: 2025-03-27 08:30 CT, ES channel 310.
Raw results: `engine/results/net/` (`run_net.sh`) and `engine/results/jitter/` (`run_jitter.sh`).

## Setup

`net_send` plays the captured MDP3 packets as UDP multicast (239.255.31.10:14310) on loopback with
TTL 0, at the recorded pace or faster, and appends its send time to each datagram. `net_recv` is the
engine fed from a socket. One clock is shared by the sender, the kernel and the engine
(`mach_absolute_time`; the kernel's receive timestamp comes from `SO_TIMESTAMP_MONOTONIC`), so
every packet is timed through:

| Segment | From → to |
|---|---|
| send→kernel | `sendto()` called → kernel receive timestamp on the receiving socket |
| kernel→engine | kernel timestamp → `recvmsg()` returned to the engine (queueing, spin poll or wake-up, system call) |
| engine | stages 2–7: parse, decode, apply, top of book, strategy, out (hash book) |
| **kernel→out** | kernel→engine + engine |

Lost datagrams are counted from gaps in the MDP sequence numbers.

## #9 Results (`run_net.sh`, times in µs)

| Pace | Receive | Lost | kernel→engine p50 / p99 | engine p50 / p99 | kernel→out p50 / p99 / p99.9 |
|---|---|---|---|---|---|
| x1 (08:30–08:32) | spin | 0 | 12.8 / 158 | 0.21 / 0.92 | 13.0 / 158 / 469 |
| x1 | block | 0 | 38.3 / 290 | 0.71 / 3.38 | 39.3 / 292 / 1,284 |
| x100 (92 k pkt/s) | spin | 0 | 1.17 / 2.04 | 0.08 / 0.38 | 1.25 / 2.42 / 17.1 |
| x100 | block | 0 | 3.96 / 19.7 | 0.17 / 0.50 | 4.17 / 20.0 / 105 |
| as fast as possible (~125–130 k pkt/s) | spin | 0.89% | 1.33 / 3.29 | 0.08 / 0.38 | 1.42 / 3.62 / 35.9 |
| as fast as possible | block | 3.56% | 3.25 / 14.0 | 0.12 / 0.46 | 3.42 / 14.3 / 55.7 |
| as fast as possible, 256 KB buffer | block | 4.45% | 3.04 / 19.6 | 0.17 / 0.50 | 3.21 / 20.0 / 252 |

Findings:
1. **The engine is about 1–2% of the path.** At recorded pace the engine's mean is 0.25 µs of a
   21 µs mean kernel→out (spin). Making the order book faster no longer moves the total; the
   operating system's network path does.
2. **macOS loopback delivers about 125–130 k packets per second, then queues and drops.** At x1000
   and above, send→kernel grows to ~55 ms and 0.9–3.6% of packets are lost even with a spinning
   receiver that keeps kernel→engine at ~1 µs. The receiver is not the bottleneck: packets are
   dropped before they reach the socket. A blocking receiver with a small buffer loses the most (4.4%).
   A real feed handler must detect these gaps and recover (the next problem a production engine solves).
3. **Spinning is fast only when busy.** At x100 spin gives 1.2 µs, at recorded pace 12–15 µs: with
   few packets the kernel's own delivery path goes idle and has to wake for each one. This floor
   (~11 µs median at recorded pace) is in the kernel, below anything the engine's thread controls.

## #10 Results (`run_jitter.sh`, times in µs)

Settings (`engine/include/tickscope/rt.hpp`): **none** = default; **qos** = QoS user-interactive
(performance cores, first among normal threads); **rt** = qos + real-time time-constraint policy
(200 µs of every 1000 µs).

**Busy loop** (what a spinning thread loses):

| Setting | Time lost | Gaps > 1 µs per s | Largest gap |
|---|---|---|---|
| none | 0.31% | 310 | 2,867 |
| qos | 0.18% | 219 | 628 |
| rt | 18.3% | 1,408 | 784,357 |

**Wake every 1 ms** (what a blocking receive pays):

| Setting | p50 late | p99 | p99.9 | max |
|---|---|---|---|---|
| none | 214 | 491 | 2,097 | 7,391 |
| qos | 215 | 1,131 | 10,621 | 13,506 |
| rt | **9.3** | **37** | **67** | **131** |

**Engine fed from the network at recorded pace** (08:30:00–08:31:00 CT, no losses in any run):

| Receive | Setting | kernel→out p50 / p99 / p99.9 |
|---|---|---|
| spin | none | 15.7 / 559 / 1,037 |
| spin | qos | 14.1 / 320 / 1,025 |
| spin | rt | 11.4 / 525 / 11,455 |
| block | none | 12.8 / 155 / 527 |
| block | qos | 13.2 / 178 / 591 |
| block | **rt** | **11.0 / 83 / 452** |

Findings:
1. **A real-time thread must not spin.** macOS gives a time-constraint thread priority only for its
   declared computation; a thread that keeps running is throttled (18% of time lost, one 0.78 s
   stall). The real-time policy is for a thread that wakes, works briefly and sleeps.
2. **For a thread that sleeps, the real-time policy is decisive.** A default thread woken by a 1 ms
   timer is ~214 µs late (timer coalescing); QoS alone does not help. With the real-time policy it is
   9 µs late at the median and 37 µs at p99, about 20x better.
3. **Best setup on this Mac: blocking receive + real-time policy.** kernel→out p99 83 µs vs 559 µs for
   the default spinning receiver (-85%); p99.9 452 µs vs 1,037 µs. QoS alone helps a spinning thread
   (p99 559 → 320 µs) but not a blocking one.
4. Run-to-run variation on a desktop is large (the blocking default gave 38 µs median in the #9 run
   and 12.5 µs here); compare settings within one run, as the tables above do.

## What is left (needs Linux)

The remaining median (~11 µs) and tail are inside the macOS network stack and scheduler, which a
laptop does not let us isolate. On Linux: isolate cores (`isolcpus`, `nohz_full`), pin the receive
thread (`rt.hpp` already supports `--cpu`), `SCHED_FIFO` + `mlockall`, socket busy polling
(`SO_BUSY_POLL`), interrupt affinity, then kernel bypass (DPDK, ef_vi) with a real NIC and
hardware timestamps, timed with `rdtsc`.
