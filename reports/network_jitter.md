# Network receive (#9) and system jitter (#10) on macOS and Linux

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

## #10b The same measurements on Linux (course VM)

Machine: course virtual machine (KVM), AMD EPYC Milan, 192 vCPUs, Ubuntu 22.04 (Linux 5.15), g++ 11.4
-O2, clock source `kvm-clock`, stage timing with `rdtsc` (9.8 ns resolution, 16.8 ns per read).
No root: `nice -20`, `SCHED_FIFO` and `mlockall` were refused, and core isolation (`isolcpus`,
`nohz_full`) could not be set, so the only tuning available was pinning a thread to one core
(core 100; the sender on core 102). Everything ran with `engine/run_linux.sh`; raw summaries are in
`engine/results/linux/`.

### Engine (`run_bench.sh`, back to back, mean ns per packet)

| Version | Linux total | Linux 4_apply | Linux packets/s | Mac total | Mac 4_apply | Mac packets/s |
|---|---|---|---|---|---|---|
| baseline | 314 | 173 | 2.88 M | 101 | 59.5 | 8.99 M |
| flat | 257 | 126 | 3.44 M | 84 | 43.0 | 10.73 M |
| pool | 244 | 114 | 3.61 M | 76 | 35.5 | 11.74 M |
| hash | 217 | 89 | 4.00 M | 60 | 20.1 | 14.36 M |

All four books produce identical output on Linux (88.053% of MBP-10 levels matched without warm-up,
the same as on the Mac). The ranking of the optimizations is the same on both machines: hash cuts
the apply stage by 48% on Linux (66% on the Mac) and raises throughput by 39% (60%). The VM is about
3.5x slower per packet. Part of the Linux per-stage numbers is the timer itself: one `rdtsc` read
costs 16.8 ns, so stages 1, 6 and 7 (~17–21 ns) are almost pure measurement overhead.

### Load (`run_stress.sh`, total p99)

| Run | Speed | Offered avg | Linux baseline | Linux hash | Mac baseline | Mac hash |
|---|---|---|---|---|---|---|
| 1 day | x1000 | 1.71 M/s | 1.1 ms | 459 µs | 41 µs | 19 µs |
| 1 day | x3000 | 5.14 M/s | 177 ms (saturated) | 59 ms (saturated) | 410 µs | 127 µs |
| 3 days merged | x1000 | 3.94 M/s | 311 ms (saturated) | 67 ms (saturated) | 769 µs | 244 µs |
| 3 days merged | x3000 | 11.82 M/s | 696 ms | 454 ms | 120 ms (saturated) | 7.3 ms |

One rule explains both machines: the queue grows without bound once the average offered rate passes
the back-to-back capacity (Linux 2.6–4.0 M packets/s, Mac 5.7–14 M depending on version and how many books are live). Below that point the p99 is set by
bursts (the busiest millisecond holds 111–131 packets). The faster book moves the saturation point
up and, past it, grows the queue more slowly.

### Network receive (`run_net.sh`, µs)

| Pace | Receive | Lost | kernel→out p50 / p99 / p99.9 (Linux) | Lost | kernel→out p50 / p99 / p99.9 (Mac) |
|---|---|---|---|---|---|
| x1 | spin | 0 | **3.5 / 17.9 / 191** | 0 | 13.0 / 158 / 469 |
| x1 | block | 0 | 9.1 / 136 / 191 | 0 | 39.3 / 292 / 1,284 |
| x100 (92 k pkt/s) | spin | 0 | 2.7 / 25.0 / 163 | 0 | 1.25 / 2.42 / 17.1 |
| x100 | block | 0.28% | 5.5 / 2,985 / 6,512 | 0 | 4.17 / 20.0 / 105 |
| as fast as possible | spin | 0.008% (241 k pkt/s) | 2.8 / 41.2 / 1,097 | 0.89% (124 k pkt/s) | 1.42 / 3.62 / 35.9 |
| as fast as possible | block | 0 (230 k pkt/s) | 10.0 / 40.0 / 453 | 3.56% (131 k pkt/s) | 3.42 / 14.3 / 55.7 |

1. **Linux loopback is faster at low rates and carries twice the rate.** At recorded pace a spinning
   receiver gets the packet 3.5 µs after the kernel has it (13 µs on the Mac), and send→kernel is
   ~3 µs instead of 80 µs. Linux sustains ~240 k packets/s with almost no loss; the Mac stops near
   130 k and drops 1–4%.
2. **The engine is now a visible share of the path:** stages 2–7 take 0.43 µs of a 3.5 µs median
   (~12%, vs 1–2% on the Mac), so on a faster network path code-level work matters again.
3. **Spinning wins on Linux.** At recorded pace spin gives p99 18 µs vs 136 µs for blocking, the
   opposite of the Mac result. The blocking receiver also produced the worst outliers (one run at
   x100 lost 0.28% with a 3 ms p99): when the thread sleeps, packets wait for it to be scheduled.

### Jitter (`run_jitter.sh`, µs)

| Test | default | pinned | pinned + RT (refused) |
|---|---|---|---|
| Busy loop: time lost / gaps per s / largest gap | 1.75% / 1,250 / 1,437 | 1.77% / 1,250 / 1,434 | 1.80% / 1,249 / 1,579 |
| Wake every 1 ms: late p50 / p99 / p99.9 | 82.7 / 92.4 / 325 | 82.8 / 98.5 / 445 | 80.2 / 94.6 / 1,160 |
| Network, spin: kernel→out p50 / p99 / p99.9 | 3.3 / 17.8 / 223 | 3.3 / 19.1 / 269 | 3.3 / 22.9 / 372 |
| Network, block: kernel→out p50 / p99 / p99.9 | 7.0 / 97.8 / 167 | 38.8 / 160 / 331 | 38.9 / 159 / 213 |

1. **Without root, nothing reduces jitter on this VM.** A spinning thread loses 1.75% of its time in
   ~1,250 interruptions per second (largest 1.4 ms), with or without pinning: the interruptions come
   from the hypervisor and kernel ticks, which only core isolation (`isolcpus`, `nohz_full`) and a
   dedicated host would remove. That is about 6x the Mac's 0.3%.
2. **Timer wake-ups are ~83 µs late at the median, and timer slack explains 50 µs of it.** Linux lets
   the kernel delay a normal thread's timed sleep by its timer slack (default 50 µs) to batch wake-ups.
   `prctl(PR_SET_TIMERSLACK, 1)` needs no root (`--rt slack`, `engine/run_slack.sh`) and cuts the
   lateness from 80.5 to 31.3 µs at the median and from 90 to 41 µs at p99; the remaining ~30 µs is
   the cost of waking a virtual CPU. It does not help a blocking socket receiver (kernel→out p99
   137 → 138 µs): that thread is woken by an arriving packet, not by a timer. The Mac default was
   214 µs, and 9 µs with the macOS real-time policy.

   | Wake every 1 ms (µs late) | p50 | p99 | p99.9 |
   |---|---|---|---|
   | default | 80.5 | 90.4 | 276 |
   | pinned | 82.5 | 97.7 | 494 |
   | **timer slack 1 ns** | **31.3** | **40.8** | **138** |
   | pinned + timer slack | 30.7 | 41.8 | 319 |

3. **Pinning hurts a blocking receiver on a VM** (median 7 → 39 µs): a pinned thread must wait for its
   own idle virtual CPU to be woken by the hypervisor, while an unpinned one runs on whichever core is
   already awake. A spinning thread keeps its core awake and is unaffected.

### Mac vs Linux: which setup to use

| | macOS laptop | Linux VM (no root) |
|---|---|---|
| Best receive setup | block + real-time policy (p99 83 µs) | spin, unpinned or pinned (p99 18 µs) |
| What limits it | OS network path (~11 µs median), scheduler | hypervisor interruptions (1.75% of time), timer slack |
| Loopback capacity | ~130 k packets/s, then loss | ~240 k packets/s, no loss |
| Engine share of kernel→out | 1–2% | ~12% |

## What is left

Measured on Linux without root: the tuning that needs privileges is untested — core isolation
(`isolcpus`, `nohz_full`), `SCHED_FIFO` + `mlockall`, interrupt affinity, socket busy polling
(`SO_BUSY_POLL`), then kernel bypass (DPDK, ef_vi) with a real NIC and hardware timestamps on bare
metal. Without root, timer slack (done above) was the one setting left; a longer, repeated run would measure
run-to-run spread on the shared VM (the blocking receiver's median moved from 7 to 19 µs between two runs).
