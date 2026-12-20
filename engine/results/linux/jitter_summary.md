# System jitter (#10)

Settings (`include/tickscope/rt.hpp`), macOS: **none** = default; **qos** = QoS user-interactive; **rt** = qos + real-time time-constraint policy (200 us of every 1000 us). Linux: **pin** = thread pinned to one core; **pin_rt** = pin + nice -20, SCHED_FIFO, mlockall (the Applied column says what the system accepted). Times in microseconds.

## Busy loop: time the thread did not run

| Setting | Applied | Gaps > 1 us per second | Time lost | Largest gap | 10-50 / 50-100 / 100-500 / 500-1000 / >1000 us gaps |
|---|---|---|---|---|---|
| none | default scheduling | 1,250 | 1.751% | 1,437 | 10581 / 210 / 202 / 15 / 5 |
| pin | pinned to cpu 100 | 1,250 | 1.769% | 1,434 | 10503 / 208 / 212 / 24 / 9 |
| pin_rt | pinned to cpu 100, nice -20 REFUSED (Permission denied), SCHED_FIFO REFUSED (Operation not permitted), mlockall REFUSED | 1,249 | 1.795% | 1,579 | 11506 / 250 / 205 / 30 / 10 |

## Sleep until a deadline every 1 ms: how late the thread wakes

| Setting | Applied | mean | p50 | p90 | p99 | p99.9 | max |
|---|---|---|---|---|---|---|---|
| none | default scheduling | 83.3 | 82.7 | 87.3 | 92.4 | 325.1 | 1,449 |
| pin | pinned to cpu 100 | 84.0 | 82.8 | 88.8 | 98.5 | 444.8 | 1,753 |
| pin_rt | pinned to cpu 100, nice -20 REFUSED (Permission denied), SCHED_FIFO REFUSED (Operation not permitted), mlockall REFUSED | 85.1 | 80.2 | 85.2 | 94.6 | 1159.5 | 4,425 |

## Engine fed from the network at recorded pace (08:30:00-08:31:00 CT)

| Receive | Setting | Packets | Lost | kernel→engine p50 / p99 / p99.9 | engine p50 / p99 / p99.9 | kernel→out p50 / p99 / p99.9 |
|---|---|---|---|---|---|---|
| spin | none | 61,544 | 0.000% | 2.9 / 16.3 / 222.6 | 0.4 / 1.8 / 9.3 | **3.3 / 17.8 / 222.9** |
| spin | pin | 61,544 | 0.000% | 2.9 / 17.1 / 267.7 | 0.4 / 1.9 / 10.6 | **3.3 / 19.1 / 268.8** |
| spin | pin_rt | 61,544 | 0.000% | 2.9 / 20.3 / 371.8 | 0.4 / 1.9 / 10.0 | **3.3 / 22.9 / 372.3** |
| block | none | 61,544 | 0.000% | 6.2 / 94.0 / 160.7 | 0.6 / 4.0 / 16.3 | **7.0 / 97.8 / 166.8** |
| block | pin | 61,544 | 0.000% | 38.1 / 156.7 / 330.3 | 0.7 / 4.5 / 19.1 | **38.8 / 160.4 / 330.7** |
| block | pin_rt | 61,544 | 0.000% | 38.2 / 156.1 / 208.6 | 0.6 / 4.0 / 23.1 | **38.9 / 159.4 / 212.8** |
