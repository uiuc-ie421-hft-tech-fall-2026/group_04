Clock: rdtsc, resolution 9.82 ns, overhead 16.8 ns per read. Median of runs shown.

### baseline (back to back, 5 runs, 2.88 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 17.3 | 20 | 20 | 20 |
| 2_parse | 19.1 | 20 | 50 | 381 |
| 3_decode | 33.9 | 20 | 180 | 551 |
| 4_apply | 173.3 | 140 | 701 | 2123 |
| 5_top_of_book | 30.0 | 30 | 80 | 210 |
| 6_strategy | 21.0 | 20 | 40 | 50 |
| 7_out | 18.4 | 20 | 20 | 30 |
| total | 314.0 | 270 | 1032 | 3165 |

### flat (back to back, 5 runs, 3.44 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 17.2 | 20 | 20 | 20 |
| 2_parse | 19.2 | 20 | 40 | 341 |
| 3_decode | 32.4 | 20 | 160 | 501 |
| 4_apply | 126.4 | 100 | 501 | 1452 |
| 5_top_of_book | 22.0 | 20 | 70 | 211 |
| 6_strategy | 21.2 | 20 | 40 | 60 |
| 7_out | 18.4 | 20 | 20 | 30 |
| total | 256.8 | 220 | 801 | 2384 |

### hash (back to back, 5 runs, 4.00 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 17.0 | 20 | 20 | 20 |
| 2_parse | 18.5 | 20 | 40 | 271 |
| 3_decode | 31.1 | 20 | 150 | 421 |
| 4_apply | 89.4 | 80 | 341 | 881 |
| 5_top_of_book | 21.9 | 20 | 60 | 211 |
| 6_strategy | 20.7 | 20 | 40 | 60 |
| 7_out | 18.6 | 20 | 20 | 60 |
| total | 217.2 | 200 | 621 | 1723 |

### pool (back to back, 5 runs, 3.61 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 16.9 | 20 | 20 | 20 |
| 2_parse | 19.0 | 20 | 40 | 321 |
| 3_decode | 31.4 | 20 | 160 | 481 |
| 4_apply | 113.6 | 90 | 431 | 1212 |
| 5_top_of_book | 21.7 | 20 | 60 | 180 |
| 6_strategy | 20.8 | 20 | 40 | 50 |
| 7_out | 18.5 | 20 | 20 | 60 |
| total | 243.7 | 211 | 741 | 2143 |

### baseline (recorded pace x20, 1 runs, 0.02 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 2176.9 | 45 | 23151 | 367336 |
| 2_parse | 26.0 | 20 | 130 | 461 |
| 3_decode | 48.0 | 40 | 280 | 741 |
| 4_apply | 339.3 | 200 | 1592 | 5278 |
| 5_top_of_book | 40.1 | 30 | 260 | 421 |
| 6_strategy | 24.8 | 20 | 170 | 270 |
| 7_out | 18.6 | 20 | 30 | 90 |
| total | 2673.8 | 490 | 23910 | 368100 |

### flat (recorded pace x20, 1 runs, 0.02 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 1913.1 | 44 | 19712 | 334775 |
| 2_parse | 25.4 | 20 | 150 | 541 |
| 3_decode | 48.2 | 40 | 271 | 721 |
| 4_apply | 285.7 | 120 | 1332 | 4707 |
| 5_top_of_book | 33.7 | 20 | 260 | 441 |
| 6_strategy | 27.5 | 20 | 230 | 300 |
| 7_out | 18.9 | 20 | 30 | 200 |
| total | 2352.5 | 395 | 20441 | 337523 |

### hash (recorded pace x20, 1 runs, 0.02 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 1490.1 | 44 | 9796 | 352572 |
| 2_parse | 24.3 | 20 | 120 | 431 |
| 3_decode | 45.3 | 40 | 220 | 581 |
| 4_apply | 168.0 | 100 | 701 | 1983 |
| 5_top_of_book | 41.6 | 20 | 251 | 430 |
| 6_strategy | 26.2 | 20 | 210 | 361 |
| 7_out | 22.5 | 20 | 180 | 260 |
| total | 1818.1 | 338 | 10351 | 352993 |

### pool (recorded pace x20, 1 runs, 0.02 M packets/s)

| stage | mean ns | p50 | p99 | p99.9 |
|---|---|---|---|---|
| 1_queue | 1533.4 | 44 | 15772 | 221160 |
| 2_parse | 23.5 | 20 | 120 | 421 |
| 3_decode | 53.1 | 40 | 260 | 681 |
| 4_apply | 246.4 | 120 | 1142 | 3786 |
| 5_top_of_book | 28.4 | 20 | 220 | 461 |
| 6_strategy | 26.4 | 20 | 230 | 310 |
| 7_out | 22.6 | 20 | 200 | 290 |
| total | 1933.8 | 359 | 16421 | 222632 |


