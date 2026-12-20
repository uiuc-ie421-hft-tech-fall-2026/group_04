### 1 day (2025-04-07 open), baseline — recorded 2 k pkt/s on average, busiest ms 111 packets

| speed | offered avg | offered peak | total p50 | p99 | p99.9 | max | queue p99 |
|---|---|---|---|---|---|---|---|
| x10 | 17 k | 1.11 M | 455 ns | 10.6 µs | 261.2 µs | 2.1 ms | 9528 ns |
| x30 | 51 k | 3.33 M | 480 ns | 16.9 µs | 350.8 µs | 1.5 ms | 16.2 µs |
| x100 | 171 k | 11.10 M | 716 ns | 46.8 µs | 237.1 µs | 1.2 ms | 46.3 µs |
| x300 | 514 k | 33.30 M | 2223 ns | 185.3 µs | 1.2 ms | 1.6 ms | 184.9 µs |
| x1000 | 1.71 M | 111.00 M | 23.8 µs | 1.1 ms | 1.4 ms | 1.5 ms | 1.1 ms |
| x3000 | 5.14 M | 333.00 M | 87.5 ms | 177.2 ms | 178.7 ms | 178.8 ms | 177.2 ms |
| back to back | 2.65 M | — | 300 ns | 1112 ns | 3385 ns | 1.2 ms | 20 ns |

### 1 day (2025-04-07 open), hash — recorded 2 k pkt/s on average, busiest ms 111 packets

| speed | offered avg | offered peak | total p50 | p99 | p99.9 | max | queue p99 |
|---|---|---|---|---|---|---|---|
| x10 | 17 k | 1.11 M | 308 ns | 8805 ns | 432.3 µs | 1.7 ms | 8220 ns |
| x30 | 51 k | 3.33 M | 280 ns | 9508 ns | 291.2 µs | 1.4 ms | 9031 ns |
| x100 | 171 k | 11.10 M | 381 ns | 27.7 µs | 391.9 µs | 634.6 µs | 27.3 µs |
| x300 | 514 k | 33.30 M | 905 ns | 88.2 µs | 714.4 µs | 1.5 ms | 87.9 µs |
| x1000 | 1.71 M | 111.00 M | 4972 ns | 459.3 µs | 844.6 µs | 876.8 µs | 458.9 µs |
| x3000 | 5.14 M | 333.00 M | 31.5 ms | 59.2 ms | 59.5 ms | 59.6 ms | 59.2 ms |
| back to back | 3.96 M | — | 200 ns | 651 ns | 1733 ns | 406.5 µs | 20 ns |

### 3 days merged, baseline — recorded 4 k pkt/s on average, busiest ms 131 packets

| speed | offered avg | offered peak | total p50 | p99 | p99.9 | max | queue p99 |
|---|---|---|---|---|---|---|---|
| x10 | 39 k | 1.31 M | 458 ns | 10.2 µs | 221.1 µs | 1.7 ms | 9158 ns |
| x30 | 118 k | 3.93 M | 504 ns | 21.9 µs | 273.5 µs | 982.1 µs | 21.3 µs |
| x100 | 394 k | 13.10 M | 916 ns | 86.6 µs | 477.6 µs | 947.6 µs | 86.2 µs |
| x300 | 1.18 M | 39.30 M | 5525 ns | 1.7 ms | 2.5 ms | 2.6 ms | 1.7 ms |
| x1000 | 3.94 M | 131.00 M | 162.4 ms | 310.5 ms | 312.4 ms | 312.5 ms | 310.5 ms |
| x3000 | 11.82 M | 393.00 M | 352.5 ms | 696.3 ms | 703.6 ms | 704.2 ms | 696.3 ms |
| back to back | 2.62 M | — | 291 ns | 1172 ns | 3466 ns | 407.1 µs | 20 ns |

### 3 days merged, hash — recorded 4 k pkt/s on average, busiest ms 131 packets

| speed | offered avg | offered peak | total p50 | p99 | p99.9 | max | queue p99 |
|---|---|---|---|---|---|---|---|
| x10 | 39 k | 1.31 M | 329 ns | 8690 ns | 371.6 µs | 2.3 ms | 8034 ns |
| x30 | 118 k | 3.93 M | 317 ns | 11.3 µs | 691.9 µs | 2.4 ms | 10.9 µs |
| x100 | 394 k | 13.10 M | 470 ns | 35.7 µs | 1.5 ms | 2.1 ms | 35.3 µs |
| x300 | 1.18 M | 39.30 M | 2028 ns | 2.0 ms | 3.0 ms | 3.1 ms | 2.0 ms |
| x1000 | 3.94 M | 131.00 M | 35.4 ms | 66.9 ms | 67.2 ms | 67.2 ms | 66.9 ms |
| x3000 | 11.82 M | 393.00 M | 231.6 ms | 453.5 ms | 457.4 ms | 457.7 ms | 453.4 ms |
| back to back | 3.62 M | — | 211 ns | 761 ns | 1973 ns | 2.1 ms | 20 ns |


