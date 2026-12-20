# Latency races in ES (research question 3)

Code: `engine/src/race_scan.cpp`, `engine/run_races.sh`. Results: `engine/results/races/`
(per day and pooled: `summary.md`, `summary.json`). Figure: `docs/latency_races.png`.

## Question

How often do several participants race for the same stale price, how close are they in time, and
when does it happen? These are the races that the latency → P&L curve (`reports/latency_value.md`)
prices.

## Definition

Aquilina, Budish and O'Neill (2022, *Quarterly Journal of Economics*) define a race with exchange
message data that includes failed orders: several participants send take or cancel messages for the
same price level within a short window, at least one succeeds and at least one fails. Public market
data shows only the successes, so this study uses the closest visible footprint:

> A **race** is a best price level that disappears (the best ask moves up or the best bid moves down),
> where, within the window W before it disappeared, at least two separate matching events removed
> liquidity from that level, and at least one of them was a trade.

- Each matching event has one exchange `TransactTime`, so separate events are separate messages that
  the matching engine processed one after the other.
- A removal is an aggressive trade at that price (template 48), or a cancel. A cancel is a delete or
  quantity cut of a resting order that is not one of the trade's listed fills.
- Two kinds are counted:
  - **several takers**: ≥ 2 trade events, snipers racing each other;
  - **taker vs canceller**: a trade and a cancel, the maker trying to get out in time.
- W = 100 µs, 500 µs, 1 ms, 3 ms. The events belonging to a cleared level are consumed, so each event
  counts in one race at most.

## Data

The same 10 days as question 2: 30.8 hours of ES front month, 6.24 million contracts traded,
1.61 million best levels cleared.

## Results

| Window | Races / h | Share of level clears | Share of volume | ≥ 2 takers | Taker vs canceller | Events / race | Mean duration | Mean 1st→2nd gap |
|---|---|---|---|---|---|---|---|---|
| 100 µs | 10,786 | 20.7% | 25.2% | 56.9% | 54.5% | 2.6 | 39 µs | 29 µs |
| 500 µs | 20,021 | 38.4% | 49.8% | 57.5% | 67.5% | 3.5 | 216 µs | 120 µs |
| 1 ms | 21,181 | 40.6% | 53.8% | 56.7% | 71.4% | 3.8 | 320 µs | 158 µs |
| 3 ms | 22,671 | 43.5% | 58.3% | 55.2% | 75.3% | 4.3 | 653 µs | 281 µs |

**Gap between the first and second racer (100 µs window).** Cumulative share of races:

| ≤ 1 µs | ≤ 2 µs | ≤ 5 µs | ≤ 10 µs | ≤ 20 µs | ≤ 50 µs | ≤ 100 µs |
|---|---|---|---|---|---|---|
| 15.8% | 20.0% | 28.2% | 38.8% | 55.1% | 76.2% | 100% |

**News and volatility** (races per minute, 500 µs window):

| When | Races / min | Before |
|---|---|---|
| 2025-03-19, 13:00–13:10 CT (FOMC statement) | 587 | 106 in the previous 10 minutes (5.6x) |
| 2025-03-19, 13:10–14:50 CT (after FOMC) | 300–540 | 80–170 in the late morning |
| 2025-04-07, 09:10–09:20 CT (tariff selloff, false "pause" headline) | 2,310 | 1,070–1,270 at the open |
| 2025-03-27, ordinary day | 400–520 at the open, 140–240 midday | |
| 14:50–15:00 CT, all days | about 2x the rest of the afternoon | equity close at 15:00 CT |

**Value at stake.**
- For every contract taken in a race (500 µs window), side × (mid after − price) is **+0.20 tick at
  10 ms** and +0.17 tick at 1 s: about $2.50 per contract.
- That is gross mark-to-mid value for the winners, before fees and inventory risk. It amounts to
  about $218,000 per hour of data across the 3.1 million contracts traded in races.

## Findings

1. **Races are a large part of ES trading.**
   - With the strict 100 µs window, 21% of best-level clears are races and they carry 25% of
     front-month volume. These are the same orders of magnitude Aquilina, Budish and O'Neill report
     for FTSE 100 stocks (about a fifth of volume in races).
   - Wider windows count more (50% of volume at 500 µs), but they also pick up unrelated earlier
     activity at the level: the race duration piles up at the window's end. The 100 µs window is the
     cleaner measure.
2. **The racers are microseconds apart.**
   - In 16% of races the second participant's message is processed within 1 µs of the first.
   - In 39% it is within 10 µs, in 55% within 20 µs.
   - Being 100 µs late loses essentially every race. This matches the steep part of the
     latency → P&L curve in question 2: fills fall to 80% of the fastest copy at 100 µs and 57% at 1 ms.
3. **Races are about both sniping and escaping.** More than half the races have ≥ 2 takers, and more
   than half include a cancel: the resting maker racing to pull the stale quote while takers race to
   hit it.
4. **Races cluster around information.**
   - The FOMC statement multiplied races per minute by 5.6.
   - The 2025-04-07 tariff selloff ran at 2–5x an ordinary open.
   - The minutes before the 15:00 CT equity close doubled the afternoon rate.
   - Speed is worth most exactly when prices are being repriced.
5. **For TickScope.** The engine's own 0.06–0.3 µs is far below the 1st→2nd gaps that decide races,
   which reach down to 1–20 µs. The remaining distance is the network and OS path (#9, #10), and, in
   production, colocation and kernel bypass.

## Limitations

- **Winners only.** Failed takes and failed cancels are invisible in market data, so true race
  participation is higher than counted, and a "race" here could occasionally be two unrelated
  messages that happen to be close.
- Participants are anonymous: two events might come from the same firm.
- Only races that clear the best level are counted. Races for part of a level are missed.
- Times are the exchange's `TransactTime`: when the engine processed a message, not when it was sent.
- The time-of-day table pools different days: mornings come mostly from volatile days (03-13, 04-07,
  04-10, 04-23), middays from 03-17 to 03-20 and 03-27.

## Reproduce

```
bash engine/run_races.sh          # needs data.nosync/raw/<day>/ch310_*.slim.zst and zstd; ~1 minute
python3 engine/tools/race_plot.py
```
