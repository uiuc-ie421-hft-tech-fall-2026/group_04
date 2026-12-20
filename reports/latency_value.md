# What is speed worth? Latency → P&L in ES (research question 2)

Code: `engine/src/latency_sim.cpp`, `engine/run_latency.sh`. Results: `engine/results/latency/`
(per day and pooled: `summary.md`, `summary.json`). Figure: `docs/latency_value.png`.

## Question

TickScope's book takes 60–300 ns per packet, the network path 3–160 µs, the OS tail up to ~1 ms.
Which of these matter for P&L? This study replays real ES data and asks how the same strategy's
result changes when its reaction latency grows from 0 to 100 ms. It measures the **difference
speed makes**, not whether a strategy is profitable (finding a profitable signal is out of scope).

## Data and method

- 10 days of ES front-month MDP 3.0 data, 30.8 hours: 2025-02-11, 03-13, 03-17 to 03-20 (FOMC on
  03-19), 03-27 (full session), 04-07 and 04-10 (tariff volatility), 04-23. Front month = the outright
  with the most volume (ESH5 before the roll, ESM5 after).
- Replay in exchange time (each message's `TransactTime`). A decision made on the event stamped T
  reaches the matching engine at **T + L** and executes against the book as it is then. L covers the
  whole loop: market data to us, our processing, our order to the exchange.
  L ∈ {0, 1, 3, 10, 30, 100, 300 µs, 1, 3, 10, 30, 100 ms}.
- All copies run side by side on one replay. Orders are one contract and assumed not to change other
  participants' behaviour.
- **Queue model for resting quotes.** Ahead of us = CME's own level quantity (template 46 MBP-10,
  correct even without warm-up) minus the quantity of orders that joined after us (tracked order by
  order through `MDOrderPriority`). A trade at our price fills us when its size exceeds what is ahead;
  a trade through our price always fills us.
- **Metrics, per fill, in ES ticks** (0.25 points, $12.50):
  - spread = side × (mid at fill − price);
  - markout(H) = side × (mid at fill + H − price), for H = 100 ms, 1 s, 10 s;
  - adverse = markout − spread.
  - No fees, no rebates.

| Strategy | Rule |
|---|---|
| take_imb (0.8 / 0.9 / 0.95) | When the top-of-book imbalance (B−A)/(B+A) crosses the threshold, buy at the ask seen at decision time (sell at the bid). IOC with that limit: if the price has moved by arrival, it is a miss. |
| take_deplete, take_last | Same, but only when the thin side holds ≤ 3 lots / ≤ 1 lot. |
| take_sweep | After an aggressive trade clears the best level and the price moves, follow it at the new best price. |
| make_join | Always quote one lot at the best bid and the best ask; cancel/replace to the new best when it moves (back of the queue). |
| make_guard (0.8 / 0.95) | make_join, but pull a quote while the imbalance is against it and rejoin when it recovers. |

## Results (all days pooled; full table in `engine/results/latency/summary.md`)

| Strategy | Latency | Fills (% of fastest) | Spread / fill | Adverse 1 s | Markout 1 s / fill |
|---|---|---|---|---|---|
| take_imb_95 | 0 | 100% | −0.515 | +0.421 | **−0.094** |
| | 10 µs | 92% | −0.515 | +0.407 | −0.108 |
| | 100 µs | 80% | −0.515 | +0.382 | −0.133 |
| | 1 ms | 57% | −0.514 | +0.270 | **−0.244** |
| | 10 ms | 56% | −0.512 | +0.215 | −0.297 |
| | 100 ms | 54% | −0.514 | +0.111 | −0.403 |
| make_join | 0 | 100% | +0.571 | −0.631 | **−0.059** |
| | 10 µs | 94% | +0.572 | −0.642 | −0.070 |
| | 100 µs | 84% | +0.568 | −0.658 | −0.089 |
| | 1 ms | 55% | +0.515 | −0.691 | **−0.176** |
| | 10 ms | 45% | +0.441 | −0.692 | −0.251 |
| | 100 ms | 30% | +0.382 | −0.649 | −0.268 |
| take_sweep | 0 | 100% | −1.061 | +0.153 | **−0.908** |
| | 100 µs | 100% | −0.926 | +0.075 | −0.851 |
| | 1 ms | 94% | −0.741 | −0.037 | −0.778 |
| | 100 ms | 79% | −0.685 | +0.017 | **−0.668** |

Robustness: per day, take_imb_95 keeps 52–64% of its fills at 1 ms and make_join 44–70%, and on every
one of the 10 days the per-fill markout at 1 ms is worse than at 0 µs for both strategies.

## Findings

1. **The value of speed sits between ~30 µs and ~1 ms.**
   - From 0 to 10 µs almost nothing changes: ≤ 0.015 tick per fill, 92–94% of fills kept.
   - From 100 µs to 1 ms the taker loses a quarter of its fills and 0.11 tick per fill; the maker
     loses a third of its fills and 0.09 tick per fill.
   - Past ~1 ms the fill rate of signals flattens (the opportunity is simply gone), while adverse
     selection keeps growing slowly.
2. **Where TickScope's own latencies fall on this curve.**
   - The book (0.06–0.3 µs per packet) is deep in the flat part. Making it faster again would not move
     P&L for these strategies.
   - The network and OS path is in or next to the steep part: Linux VM spin p99 18 µs, blocking
     p99 140 µs; macOS p99 83–559 µs.
   - **Controlling the tail (spin vs block, scheduling, timer slack, kernel bypass) is worth more than
     further book optimisation.** This is the practical answer to "what should be optimised next".
3. **Speed does not create an edge.**
   - The imbalance signal predicts +0.38 to +0.42 tick of price move. Crossing the spread costs
     0.5 tick, so every taker variant loses even at L = 0 before fees.
   - The maker earns 0.57 tick of spread and loses 0.63 tick to adverse moves, because a quote that
     joins at the back of the queue fills mostly when the level is about to be run over.
   - Speed scales a strategy's edge; it does not replace it.
4. **Speed can hurt.** Following a sweep immediately pays the momentarily wide spread (−1.06 tick).
   Waiting 1–100 ms lets the book refill and improves the per-fill result from −0.91 to −0.67 tick.
   Speed is worth paying for only when the signal's edge decays faster than the spread recovers.
5. **The cost of latency comes from two channels, both visible in the table.**
   - Missed opportunities: the taker's fills at 1 ms fall to 57% of the fastest copy.
   - Worse selection among the fills that remain: adverse 1 s falls from +0.42 to +0.27 tick for the
     taker, from −0.63 to −0.69 tick for the maker.
   - For the maker the second channel is queue position: arriving later means a worse place in the
     queue, and fills that come only when the level is swept.

## Limitations

- One contract and no market impact. Real size would walk the book and change others' behaviour.
- No fees or rebates. CME exchange fees of a few tenths of a tick per contract would shift every
  curve down by the same amount and not change its shape.
- Market-data and order-entry latency are lumped into one L. Competitors keep their real (unknown)
  latencies as recorded in the data.
- Markouts use the mid, not an actual exit trade.
- The maker always joins at the back of the queue; real market makers hold queue positions over time.

## Reproduce

```
bash engine/run_latency.sh        # needs data.nosync/raw/<day>/ch310_*.slim.zst and zstd; ~2 minutes
python3 engine/tools/latency_plot.py
```
