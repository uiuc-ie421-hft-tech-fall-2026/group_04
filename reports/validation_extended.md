# Extended validation: warm-up from the previous evening, every security, more days

Produced by `engine/run_validate.sh` (`engine/src/validate.cpp`, hash book; the baseline, flat and pool books give identical counts). Times are CT unless marked UTC.

A level check compares every price level CME publishes in its MBP-10 book (template 46) with the L3 book's aggregate at that price, at the end of every matching event, for **every security** (outrights and calendar spreads). A mismatch is *missing* (the L3 book has less quantity), *extra* (more) or *count* (same quantity, different number of orders). The queue check requires every resting order a trade fills to be first in its queue. *Unknown fills* is the share of resting fills whose order the book never saw.

## 1. How far back does the replay need to start? (3/27, scored 08:30-09:00 CT, ESM5)

| Replay starts at | | ESM5 levels matched | All securities | Unknown fills |
|---|---|---|---|---|
| 03/26 16:00 | daily halt (day orders expire) | 98.12% | 98.36% | 0.40% |
| 03/26 16:45 | pre-open: orders accepted, no matching | 98.12% | 98.36% | 0.40% |
| 03/26 17:00 | the open (uncross) | 97.79% | 98.04% | 0.41% |
| 03/26 17:05 | 5 minutes after the open | 94.14% | 94.86% | 0.48% |
| 03/26 21:00 |  | 93.06% | 93.90% | 0.70% |
| 03/27 02:00 |  | 93.03% | 93.87% | 0.72% |
| 03/27 07:00 |  | 92.90% | 93.75% | 0.78% |
| 03/27 08:00 |  | 91.62% | 92.57% | 0.90% |
| 03/27 08:20 |  | 90.01% | 91.09% | 1.13% |
| 03/27 08:30 | cold start (old README number) | 88.05% | 89.27% | 1.55% |

## 2. 3/27 regular session (08:30-15:15 CT), cold vs warmed up from 16:00 CT the day before

| | Cold (starts 08:30) | Warm (starts 16:00 the day before) |
|---|---|---|
| Levels compared (all securities) | 117,134,879 | 117,142,171 |
| Matched, all securities | 97.071% | 99.126% |
| Matched, ESM5 | 96.748% | 99.017% |
| Missing / extra / count-only | 2.93% / 0.00% / 0.00% | 0.87% / 0.00% / 0.00% |
| Fills checked at front of queue | 962,082, 100.000% | 964,574, 100.000% |
| Unknown fills | 0.52% | 0.26% |
| ESM5 by level (1 ... 10) | 99.8 99.3 98.6 97.8 97.1 96.4 95.7 95.0 94.2 93.5 | 100.0 99.9 99.7 99.5 99.3 99.0 98.7 98.4 98.1 97.7 |

Warm run by security (08:30-15:15 CT):

| Security | Levels | Matched |
|---|---|---|
| ESM5 | 103,863,040 | 99.017% |
| ESU5 | 12,031,660 | 100.000% |
| ESZ5 | 1,193,579 | 99.862% |
| ESM5-ESU5 spread | 49,680 | 96.824% |
| other (42027494) | 2,285 | 99.212% |
| other (42034333) | 1,899 | 100.000% |

Every update that refers to an order the warm book never saw (8,050 over 23 hours) is either at the 16:00 CT close, when CME removes the day's expired orders, or carries an OrderID older than the first order in the data (OrderIDs increase: 99.998% of new orders have a higher ID than the one before). What is still missing is orders placed on earlier days (good-till-cancel), resting far from the price until the market reaches them.

ES status messages (template 30) in the warm-up:

| Time (CT) | Status |
|---|---|
| 03/26 16:00:00.002 | Close |
| 03/26 16:45:00.020 | Pre-open (change of trading session) |
| 03/26 16:59:30.027 | Pre-open (no-cancel period) |
| 03/26 17:00:00.003 | New price indication |
| 03/26 17:00:00.006 | Ready to trade (open) |

Pre-open (16:45-17:00 CT): the L3 book is crossed (best bid >= best ask) in 78% of ESM5 events in that half hour, as expected while nothing matches; after the 17:00 open it is never crossed.

## 3. All captured days, cold start, every security

| Day | Front | Levels | All matched | Front matched | Missing / extra / count | Queue at front | Unknown fills |
|---|---|---|---|---|---|---|---|
| Sun 2/2, weekly open 17:00 CT, first 10 min | ESH5 | 1,613,743 | 96.99% | 98.35% | 3.01 / 0.00 / 0.00 | 26,918, 100.00% | 9.27% |
| 2/11, 08:30-09:30 CT | ESH5 | 13,358,789 | 91.15% | 90.90% | 8.85 / 0.00 / 0.00 | 128,005, 100.00% | 1.08% |
| 3/13, 08:30-09:30 CT (roll week) | ESH5 | 37,609,583 | 94.34% | 95.52% | 5.66 / 0.00 / 0.00 | 265,224, 100.00% | 1.44% |
| 3/17, 11:00-15:15 CT (roll week) | ESM5 | 80,062,415 | 91.47% | 92.81% | 8.53 / 0.00 / 0.00 | 585,989, 100.00% | 0.94% |
| 3/19, 11:00-15:15 CT (FOMC 13:00 CT) | ESM5 | 89,518,158 | 94.06% | 94.72% | 5.93 / 0.00 / 0.00 | 738,440, 100.00% | 1.21% |
| 3/27, 08:30-15:15 CT | ESM5 | 117,134,879 | 97.07% | 96.75% | 2.93 / 0.00 / 0.00 | 962,082, 100.00% | 0.52% |
| 4/7, 08:30-10:30 CT (tariff sell-off) | ESM5 | 101,878,505 | 98.71% | 98.56% | 1.29 / 0.00 / 0.00 | 1,013,750, 100.00% | 4.05% |
| 4/10, 08:30-10:30 CT (CPI) | ESM5 | 50,168,893 | 98.22% | 98.26% | 1.78 / 0.00 / 0.00 | 406,951, 100.00% | 2.53% |
| 4/23, 08:30-09:30 CT | ESM5 | 25,519,146 | 97.28% | 97.56% | 2.72 / 0.00 / 0.00 | 310,365, 100.00% | 2.87% |

Across all days: no extra quantity and no count-only mismatch anywhere, zero sequence gaps, and every fill of a known resting order is at the front of its queue. Calendar spreads match worst cold (their orders rest longest, e.g. ESH5-ESM5 on 3/17); warmed up, the 3/27 ESM5-ESU5 spread goes from 75.7% to 96.8%.
