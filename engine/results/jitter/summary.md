# System jitter (#10)

Settings (`include/tickscope/rt.hpp`): **none** = default; **qos** = QoS user-interactive; **rt** = qos + real-time time-constraint policy (200 us of every 1000 us). Times in microseconds.

## Busy loop: time the thread did not run

| Setting | Applied | Gaps > 1 us per second | Time lost | Largest gap | 10-50 / 50-100 / 100-500 / 500-1000 / >1000 us gaps |
|---|---|---|---|---|---|
| none | default scheduling | 310 | 0.307% | 2,867 | 1885 / 9 / 8 / 2 / 2 |
| qos | QoS user-interactive | 219 | 0.183% | 628 | 853 / 3 / 0 / 2 / 0 |
| rt | QoS user-interactive, real-time policy (200 us of every 1000 us) | 1,408 | 18.272% | 784,357 | 9809 / 1549 / 1389 / 189 / 239 |

## Sleep until a deadline every 1 ms: how late the thread wakes

| Setting | Applied | mean | p50 | p90 | p99 | p99.9 | max |
|---|---|---|---|---|---|---|---|
| none | default scheduling | 227.4 | 214.2 | 243.3 | 490.8 | 2096.7 | 7,391 |
| qos | QoS user-interactive | 270.8 | 215.2 | 263.4 | 1130.8 | 10620.5 | 13,506 |
| rt | QoS user-interactive, real-time policy (200 us of every 1000 us) | 11.1 | 9.3 | 19.4 | 37.2 | 67.2 | 131 |

## Engine fed from the network at recorded pace (08:30:00-08:31:00 CT)

| Receive | Setting | Packets | Lost | kernel→engine p50 / p99 / p99.9 | engine p50 / p99 / p99.9 | kernel→out p50 / p99 / p99.9 |
|---|---|---|---|---|---|---|
| spin | none | 61,544 | 0.000% | 15.4 / 559.2 / 1036.8 | 0.2 / 1.5 / 3.4 | **15.7 / 559.3 / 1036.9** |
| spin | qos | 61,544 | 0.000% | 13.8 / 319.7 / 1025.2 | 0.2 / 1.4 / 3.4 | **14.1 / 320.4 / 1025.4** |
| spin | rt | 61,544 | 0.000% | 11.1 / 523.4 / 11454.6 | 0.2 / 1.4 / 3.6 | **11.4 / 524.5 / 11454.9** |
| block | none | 61,544 | 0.000% | 12.5 / 154.3 / 526.6 | 0.3 / 1.6 / 6.2 | **12.8 / 154.7 / 526.8** |
| block | qos | 61,544 | 0.000% | 12.8 / 177.7 / 590.6 | 0.2 / 1.6 / 3.6 | **13.2 / 178.0 / 590.6** |
| block | rt | 61,544 | 0.000% | 10.8 / 82.6 / 452.1 | 0.2 / 1.2 / 2.2 | **11.0 / 82.9 / 452.4** |
