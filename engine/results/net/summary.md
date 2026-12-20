# Network receive (#9)

2025-03-27 08:30 CT packets sent as UDP multicast on this machine (loopback, TTL 0) by `net_send`, received from a socket by `net_recv` (hash book). All times in microseconds.

Machine: macOS, Apple Silicon. Clocks: net `mach_absolute_time + SO_TIMESTAMP_MONOTONIC`, stages `mach_absolute_time` (41.67 ns ticks).

- **send→kernel**: `sendto()` called until the kernel queued the datagram on the receiving socket.
- **kernel→engine**: from that kernel timestamp until `recvmsg()` returned it to the engine: time waiting behind earlier packets in the socket buffer, plus the spin poll or the thread wake-up, plus the system call.
- **engine**: stages 2–7 (parse, decode, apply, top of book, strategy, out).
- **kernel→out**: kernel→engine + engine: from the kernel holding the packet to the order and snapshot being out.
- **x1** = recorded pace (08:30:00–08:32:00 CT); x10 … x1000 = the 10-minute file that many times faster; max = as fast as the sender can go.

| Run | Receive | Sent/s | Lost | Socket buffer | send→kernel p50 / p99 | kernel→engine p50 / p99 / p99.9 | engine (stages 2–7) p50 / p99 | **kernel→out** p50 / p99 / p99.9 |
|---|---|---|---|---|---|---|---|---|
| x1 | spin | 945 | 0.000% | 8,192 KB | 80.42 / 1,545 | 12.75 / 158 / 469 | 0.21 / 0.92 | **13.00 / 158 / 469** |
| x1 | block | 945 | 0.000% | 8,192 KB | 111 / 338 | 38.29 / 290 / 1,283 | 0.71 / 3.38 | **39.25 / 292 / 1,284** |
| x10 | spin | 9,214 | 0.000% | 8,192 KB | 202 / 6,890 | 12.38 / 924 / 1,941 | 0.17 / 0.62 | **12.58 / 925 / 1,941** |
| x10 | block | 9,214 | 0.000% | 8,192 KB | 146 / 5,103 | 12.33 / 673 / 1,723 | 0.21 / 0.62 | **12.54 / 673 / 1,723** |
| x100 | spin | 92,143 | 0.000% | 8,192 KB | 23.17 / 24,759 | 1.17 / 2.04 / 16.75 | 0.08 / 0.38 | **1.25 / 2.42 / 17.08** |
| x100 | block | 92,143 | 0.000% | 8,192 KB | 106 / 32,898 | 3.96 / 19.67 / 105 | 0.17 / 0.50 | **4.17 / 20.04 / 105** |
| x1000 | spin | 128,800 | 0.890% | 8,192 KB | 53,649 / 64,061 | 1.12 / 2.21 / 16.83 | 0.08 / 0.33 | **1.21 / 2.67 / 17.25** |
| x1000 | block | 128,548 | 2.076% | 8,192 KB | 55,486 / 69,086 | 3.42 / 14.12 / 40.62 | 0.12 / 0.46 | **3.62 / 14.38 / 41.00** |
| max | spin | 124,337 | 0.890% | 8,192 KB | 55,797 / 70,664 | 1.33 / 3.29 / 35.42 | 0.08 / 0.38 | **1.42 / 3.62 / 35.88** |
| max | block | 130,703 | 3.559% | 8,192 KB | 56,575 / 65,742 | 3.25 / 14.00 / 55.17 | 0.12 / 0.46 | **3.42 / 14.29 / 55.71** |
| max | spin | 137,726 | 2.372% | 256 KB | 50,511 / 69,525 | 0.67 / 4.50 / 22.25 | 0.08 / 0.33 | **0.75 / 4.71 / 22.88** |
| max | block | 125,202 | 4.449% | 256 KB | 59,068 / 72,937 | 3.04 / 19.62 / 252 | 0.17 / 0.50 | **3.21 / 19.96 / 252** |
