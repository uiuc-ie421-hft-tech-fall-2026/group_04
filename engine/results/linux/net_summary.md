# Network receive (#9)

2025-03-27 08:30 CT packets sent as UDP multicast on this machine (loopback, TTL 0) by `net_send`, received from a socket by `net_recv` (hash book). All times in microseconds.

Machine: Linux 5.15.0-91-generic x86_64. Clocks: net `CLOCK_REALTIME + SO_TIMESTAMPNS`, stages `rdtsc` (20.03 ns ticks).

- **send→kernel**: `sendto()` called until the kernel queued the datagram on the receiving socket.
- **kernel→engine**: from that kernel timestamp until `recvmsg()` returned it to the engine: time waiting behind earlier packets in the socket buffer, plus the spin poll or the thread wake-up, plus the system call.
- **engine**: stages 2–7 (parse, decode, apply, top of book, strategy, out).
- **kernel→out**: kernel→engine + engine: from the kernel holding the packet to the order and snapshot being out.
- **x1** = recorded pace (08:30:00–08:32:00 CT); x10 … x1000 = the 10-minute file that many times faster; max = as fast as the sender can go.

| Run | Receive | Sent/s | Lost | Socket buffer | send→kernel p50 / p99 | kernel→engine p50 / p99 / p99.9 | engine (stages 2–7) p50 / p99 | **kernel→out** p50 / p99 / p99.9 |
|---|---|---|---|---|---|---|---|---|
| x1 | spin | 945 | 0.000% | 416 KB | 3.61 / 25.70 | 3.02 / 15.80 / 189 | 0.43 / 2.27 | **3.46 / 17.87 / 191** |
| x1 | block | 945 | 0.000% | 416 KB | 3.31 / 28.75 | 8.18 / 133 / 185 | 0.65 / 4.57 | **9.14 / 136 / 191** |
| x10 | spin | 9,214 | 0.000% | 416 KB | 2.56 / 5.79 | 2.32 / 35.56 / 221 | 0.30 / 1.19 | **2.65 / 36.05 / 222** |
| x10 | block | 9,214 | 0.000% | 416 KB | 2.21 / 5.60 | 4.13 / 43.65 / 607 | 0.33 / 1.27 | **4.53 / 44.30 / 609** |
| x100 | spin | 92,144 | 0.000% | 416 KB | 2.63 / 4.77 | 2.43 / 24.69 / 162 | 0.21 / 0.77 | **2.67 / 25.02 / 163** |
| x100 | block | 92,143 | 0.275% | 416 KB | 2.43 / 4.13 | 5.19 / 2,983 / 6,511 | 0.25 / 1.21 | **5.53 / 2,985 / 6,512** |
| x1000 | spin | 226,977 | 0.000% | 416 KB | 2.81 / 4.69 | 3.00 / 25.66 / 202 | 0.20 / 0.70 | **3.21 / 25.95 / 204** |
| x1000 | block | 226,356 | 0.000% | 416 KB | 2.59 / 4.48 | 9.54 / 34.58 / 482 | 0.21 / 0.71 | **9.77 / 34.88 / 484** |
| max | spin | 240,683 | 0.008% | 416 KB | 2.55 / 4.48 | 2.61 / 40.76 / 1,094 | 0.20 / 0.74 | **2.83 / 41.19 / 1,097** |
| max | block | 230,391 | 0.000% | 416 KB | 2.62 / 4.26 | 9.77 / 39.65 / 452 | 0.21 / 0.71 | **9.99 / 39.99 / 453** |
| max | spin | 244,392 | 0.000% | 416 KB | 2.56 / 4.72 | 2.59 / 65.09 / 625 | 0.20 / 0.71 | **2.81 / 66.01 / 627** |
| max | block | 163,967 | 0.280% | 416 KB | 2.63 / 4.91 | 6.20 / 83.98 / 3,185 | 0.22 / 0.75 | **6.44 / 85.32 / 3,185** |

