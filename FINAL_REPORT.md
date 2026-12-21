# TickScope: From Exchange Packets to Latency-Sensitive Execution in E-mini S&P 500 Futures

**University of Illinois Urbana-Champaign**  
IE 421 / High-Frequency Trading Technology  
Yaru Guan, Yue Wu, Zhengtao Yu  
December 2026

## Abstract

TickScope reconstructs a market-by-order book from CME Globex incremental packets and uses it to study where latency affects execution. Replaying the evening before the March 27, 2025 session raises agreement with CME's published depth from 97.071% to 99.126% across securities. On an Apple M4 Pro, changing the layout of price levels, queues and the order index reduces mean book-update time from 59.5 to 20.1 ns. The full in-memory path reaches 14.36 million packets per second. With recorded-pace UDP loopback, the best tested macOS configuration has a kernel-to-output p99 of 82.9 µs. Across 30.8 hours of front-month data, a simulated imbalance taker retains 79.9% of its zero-delay fills at 100 µs and 56.6% at 1 ms. Its one-second markout is already negative at zero delay. These results make receive-path delay a plausible engineering target for this workload while leaving live profitability open.

## Research design
An order can lose queue priority, change quantity or disappear before a trading strategy can react. A useful replay must preserve order identity and event order before a speed improvement has an economic interpretation. TickScope first follows each packet to a local output buffer. A separate simulation varies the time at which a hypothetical order reaches the exchange.

| Experiment | Sample | Primary outcome |
| --- | --- | --- |
| Book validation | Nine capture dates, all securities | Matched level checks and queue positions |
| Engine timing | March 27, 08:30–09:00 CT, 1,595,181 packets | Time per packet and throughput |
| Socket replay | Recorded-pace loopback on two hosts | Kernel-to-output latency |
| Execution and races | Ten dates, 30.835 hours of front-month ES | Fills, markouts and best-level clears |

*Table 1. Each experiment has its own sample and measurement boundary. The validation and execution panels overlap.*

The project archive includes the implementation, per-run timings and daily research outputs. [Appendix: Reproduction record](#appendix-reproduction-record) identifies the evidence that can be regenerated without the underlying course captures.

## Market data and sample construction

**Source and record structure.** The course provided CME Globex packet captures covering February 1 through April 30, 2025. TickScope selects 10-minute files and filters UDP multicast packets to market-data channel 310. Each retained record contains the capture timestamp in nanoseconds, destination IP address, destination port, payload length and the original payload. Capture-time gaps determine replay pacing. Exchange event timestamps determine when simulated decisions and executions occur.

**What the feed contains.** CME Market Data Platform 3.0 (MDP 3.0) uses Simple Binary Encoding (SBE). The decoded order events contain an instrument identifier, OrderID, side, price, displayed quantity, update action and queue priority. CME also publishes aggregate depth for up to ten price levels on each side, which provides a reference for checking order-level reconstruction. The dataset contains incremental updates only. An order already resting at the beginning of a capture can affect published depth before its first observed update.

| Historical sample | Dates in 2025 | Coverage and use |
| --- | --- | --- |
| Depth and queue validation | Feb 2, 11; Mar 13, 17, 19, 27; Apr 7, 10, 23 | Nine cold-start windows, all observed securities, including outrights and calendar spreads. |
| Execution and race study | Feb 11; Mar 13, 17–20, 27; Apr 7, 10, 23 | Ten front-month windows, 30.835 hours in total. The race scan observes 6,238,579 traded contracts. |
| In-memory benchmark | Mar 27, 08:30–09:00 CT | 1,595,181 packets replayed identically across four book implementations. |

*Table 2. The source archive spans three months. The empirical samples consist of selected windows within that period. March 18 and 20 appear only in the execution panel, while February 2 appears only in the validation panel.*

**Contract roll and units.** The execution study selects the most actively traded outright in each window. In the sampled dates, ESH5 (March contract, SecurityID 5002) is used on February 11 and March 13. ESM5 (June contract, SecurityID 4916) is used from March 17 onward. Prices in the research tables use ES ticks of 0.25 index points, worth USD 12.50 per contract. Reported session times use US Central time.

**Data available with the project.** The project retains daily and per-run JSON outputs, summary tables and viewer images. The original exchange packets and schema files remain outside the distribution. The constructed feed used in [Appendix: Reproduction record](#appendix-reproduction-record) provides a separate functional test.

## Reconstructing the order book
Channel 310 carries incremental updates for CME ES outrights and spreads. Template 46 associates order updates with published price-level changes. Template 47 carries order updates that leave the top ten levels unchanged. Validation and viewer paths also read template 48, whose trade summaries identify filled orders. The timed decoder skips trade summaries. TickScope stores integer price mantissas and derives each security's tick from observed prices before timing because the captures omit instrument definitions.

**One update, two representations.** The order index maps an OrderID to its security, side, price, displayed quantity and queue position. A new order adds quantity and a queue entry. A reduction with unchanged priority updates the entry in place. A new price or priority requires removal and reinsertion in priority order. Deletion removes the remaining displayed quantity. These operations support both a level total and an ordered list of contributors to that total.

**Seven measured stages.** Replay records queue delay, framing, SBE decoding, book update, best bid/ask lookup, a strategy stub and local output. The stub joins the larger side when its displayed quantity exceeds four times the opposite side. A local ring records the outbound message. The live engine separately publishes a versioned snapshot to shared memory, allowing the viewer to read a consistent copy without holding up the writer.

![Archived native viewer during historical ES replay (project file `docs/viewer.png`). Each block represents a resting order, with queue fronts facing the central price columns. The right-hand panels show quotes and trades, cumulative depth and packet timing.](figures/viewer.jpg)

*Figure 1. Archived native viewer during historical ES replay (project file `docs/viewer.png`). Each block represents a resting order, with queue fronts facing the central price columns. The right-hand panels show quotes and trades, cumulative depth and packet timing.*

## Validation against exchange depth
At scored matching-event boundaries the validator checks quantity and order count at published prices. For the set of known resting orders at price $p$ on the relevant side, define

$$
\widehat Q_p=\sum_{i:p_i=p}q_i,\qquad \widehat N_p=\sum_{i:p_i=p}1,\qquad
E_p=\mathbf{1}\{(\widehat Q_p,\widehat N_p)=(Q_p^{\rm CME},N_p^{\rm CME})\}.
$$

The match rate averages $E_p$ over level checks. The same price can be checked repeatedly. A separate queue check asks whether an identifiable resting fill was at the head of its queue after accounting for other fills in the event.

| March 27 comparison | Cold start | Prior-evening start |
| --- | --- | --- |
| ESM5, opening half-hour, exact levels | 88.053% | 98.124% |
| Full captured session, all securities, checks | 117,134,879 | 117,142,171 |
| Full captured session, all securities, exact | 97.071% | 99.126% |
| Known resting fills checked, all securities | 962,082 | 964,574 |
| Unknown share of resting fills, all securities | 0.515% | 0.258% |

*Table 3. Both runs score from 08:30 CT. The warm run begins reconstruction at 16:00 CT the previous day. The number of eligible level checks differs slightly across runs.*

![Full captured session, ESM5. Overnight history lifts agreement at the tenth level from 93.51% to 97.73%. At the best level agreement is already 99.83% in the cold run.](figures/depth.png)

*Figure 2. Full captured session, ESM5. Overnight history lifts agreement at the tenth level from 93.51% to 97.73%. At the best level agreement is already 99.83% in the cold run.*

Across the nine cold runs, TickScope performed 516,864,111 level checks and reported all 4,437,724 checked resting fills at the queue front. That denominator excludes fills referencing unseen orders. The project reports zero sequence gaps, excess-quantity mismatches and count-only discrepancies. The remaining shortfalls are consistent with orders that predate the capture. A starting snapshot would allow that explanation to be tested directly.

*Source: March 27 start-time experiment and nine cold runs in `engine/results/validation/`.*

## Engine performance and burst capacity
Four implementations process the same updates. The baseline uses a tree for price levels, a node-based hash map for orders and a linked list for each queue. Flat levels replace the tree with tick-indexed slots. The pool version stores orders together and links queue entries by pool index. The final version adds a linear-probing OrderID index with backward-shift deletion. On the cold March 27 opening replay, all four give 11,398,635 exact level checks out of 12,945,176.

| Book | Apply mean | Total mean | Total p99 | Total p99.9 | M packets/s |
| --- | --- | --- | --- | --- | --- |
| Baseline | 59.5 | 101.4 | 417 | 1,208 | 8.99 |
| Flat levels | 43.0 | 83.6 | 292 | 875 | 10.73 |
| Order pool | 35.5 | 76.3 | 250 | 750 | 11.74 |
| Open-addressed hash | 20.1 | 60.2 | 208 | 542 | 14.36 |

*Table 4. Apple M4 Pro, clang `-O2`, back-to-back March 27 replay. Times in ns per packet. Each entry is the median of its statistic over five interleaved runs. Throughput uses total elapsed run time.*

Relative to baseline, the final version cuts mean apply time by 66.2% and full-path mean by 40.6%, and increases throughput by 59.7%. The Mac clock advances in 41.67 ns ticks. Means can fall between ticks, while per-packet percentiles are quantized. On the AMD EPYC course VM the same sequence reduces mean total latency from 314.0 to 217.2 ns and raises throughput from 2.88 to 4.00 million packets/s.

**Burst arrivals change the latency budget.** Paced replay schedules packets using recorded interarrival gaps divided by a speed factor. The three-stream case overlays three days in relative time and separates their security and order identifiers. Now full-path latency includes lateness relative to a packet's scheduled arrival.

| Workload | Speed | Offered M pkt/s | Baseline p99 | Hash p99 |
| --- | --- | --- | --- | --- |
| April 7 open | $1{,}000\times$ | 1.71 | 40.6 µs | 18.9 µs |
| April 7 open | $3{,}000\times$ | 5.14 | 410.4 µs | 127.4 µs |
| Three days | $1{,}000\times$ | 3.94 | 768.6 µs | 243.5 µs |
| Three days | $3{,}000\times$ | 11.82 | 119.8 ms | 7.3 ms |

*Table 5. Selected macOS stress runs. Offered rates are averages. Bursts can exceed capacity even at lower average loads.*

At the largest offered load, hash-book queue delay alone reaches 7.3 ms at p99. The merged streams deliver 11.82 M packets/s on average against a measured back-to-back capacity of 11.78 M packets/s. This leaves little room for the engine to catch up after a burst.

*Source: `engine/results/summary.md`, `stress_summary.md`, and `linux/summary.md`.*

## Socket delivery and scheduling
A sender replays captured datagrams as UDP multicast on loopback. The kernel timestamps receipt. The engine timestamps processing start and local output on a compatible clock. For one packet, the measured interval is

$$
t_{\rm out}-t_{\rm kernel}=(t_{\rm start}-t_{\rm kernel})+(t_{\rm out}-t_{\rm start}).
$$

The first term includes kernel delivery and scheduling, and the second covers engine processing. The table reports percentiles calculated separately for each interval.

| Host | Receive configuration | Output p50 | Output p99 | Engine p99 |
| --- | --- | --- | --- | --- |
| Mac | Spin, default | 15.7 | 559.3 | 1.5 |
| Mac | Block, default | 12.8 | 154.7 | 1.6 |
| Mac | Block, real-time policy | 11.0 | 82.9 | 1.2 |
| Linux VM | Spin, default | 3.3 | 17.8 | 1.8 |
| Linux VM | Block, default | 19.1 | 137.4 | 4.2 |

*Table 6. March 27, 08:30–08:31 CT at recorded pace. Output latency starts at kernel receipt. All times are microseconds. Each row received 61,544 packets, with zero reported loss.*

Holding the default policy fixed, switching from spin to block lowers macOS p99 by 404.6 µs and raises the Linux VM p99 by 119.6 µs. Adding the macOS real-time policy to blocking receive reduces its p99 by another 71.8 µs. In a separate test of periodic 1 ms deadlines, this policy reduces median wake-up lateness from 214.2 to 9.3 µs. Its CPU budget makes the same policy a poor fit for sustained spinning.

**What carries across hosts?** The Linux VM lacked permission for real-time scheduling. Pinning the receiver to one core left interruptions in a busy loop essentially unchanged. Reducing timer slack on that VM lowered median periodic wake-up lateness from 80.5 to 31.3 µs, yet the default blocking receiver and the low-slack receiver had similar output p99s (137.4 and 138.2 µs). A change that improves timer behavior need not improve a socket receiver.

**Measurement boundary.** Loopback omits the physical NIC, switching, outbound transit and exchange processing. The measured intervals establish a local scheduling effect. A physical-link experiment with hardware timestamps could determine how much of this effect survives in deployment. Logging packet-level arrivals and outputs would also distinguish isolated stalls from bursts that delay subsequent packets.

*Source: `engine/results/jitter/summary.md` and `engine/results/linux/jitter_summary.md`.*

## Execution outcomes in exchange time
Ten front-month ES capture windows span February 11 to April 23, 2025. A decision stamped $T$ reaches the simulated exchange at $T+L$. Each strategy runs at twelve delays from zero to 100 ms. The imbalance taker buys or sells when $(B-A)/(B+A)$ crosses a threshold of magnitude 0.95, where $B,A$ are best bid and ask quantities. Its one-contract order can execute only at its limit or better. The join-best maker quotes on both sides and rejoins at the back after repricing. Its queue-ahead estimate combines CME's displayed level quantity with orders observed to join later.

**Outcomes.** Fill retention is $F(L)/F(0)$ for the same strategy. For sign $s$, fill price $P$, and midpoint $m$ one second after the fill, the markout in ES ticks is $s(m-P)/0.25$. An ES tick is USD 12.50 per contract. Markouts include the quoted spread paid or earned. Fees, rebates, market impact and inventory liquidation costs are outside the simulation.

![Results pooled across the ten capture windows. Points show tested nonzero delays on a logarithmic axis. Shading marks 30 µs to 1 ms. At zero delay the one-second markouts are $-0.094$ tick for the taker and $-0.059$ tick for the maker.](figures/latency.png)

*Figure 3. Results pooled across the ten capture windows. Points show tested nonzero delays on a logarithmic axis. Shading marks 30 µs to 1 ms. At zero delay the one-second markouts are $-0.094$ tick for the taker and $-0.059$ tick for the maker.*

Imbalance-taker retention falls from 87.6% at 30 µs to 56.6% at 1 ms. At zero delay the favorable post-fill move averages 0.421 tick against a spread cost of 0.515 tick. At 1 ms that move is 0.270 tick against a 0.514-tick cost. The spread cost barely changes, while more of the directional move precedes execution.

**A counterexample.** A taker that follows a sweep trades after the best level has been exhausted. Its one-second markout improves from $-0.908$ tick at zero delay to $-0.778$ at 1 ms as the initial spread cost narrows from 1.061 to 0.741 ticks. Delay changes both the quoted price and the set of opportunities that survive. A per-fill comparison therefore reflects selection as well as timing.

*Source: `engine/src/latency_sim.cpp` and `engine/results/latency/summary.json`.*

## A public-feed proxy for latency races
[Aquilina, Budish and O'Neill (2022)](#references) use exchange messages that include unsuccessful attempts to trade or cancel. CME incremental data record successful removals but omit failed attempts and participant identities. TickScope flags a best level that disappears after two or more distinct matching events remove liquidity there within a window $W$, including at least one trade. A cancellation can also contribute, and two events can originate from the same firm.

| Window $W$ | Flagged clears/h | Clears flagged | Volume share | Mean first gap |
| --- | --- | --- | --- | --- |
| 100 µs | 10,786 | 20.7% | 25.2% | 29 µs |
| 500 µs | 20,021 | 38.4% | 49.8% | 120 µs |
| 1 ms | 21,181 | 40.6% | 53.8% | 158 µs |
| 3 ms | 22,671 | 43.5% | 58.3% | 281 µs |

*Table 7. Window sensitivity over 6,238,579 traded contracts and 1,606,922 best-level clears. Each qualifying clear counts once, regardless of how many messages contributed.*

At 100 µs, 332,581 clears qualify. Among these, 55.1% have a first-to-second event gap within 20 µs, including 15.8% within 1 µs. Increasing $W$ to 500 µs nearly doubles the share of volume classified as racing. A longer window can group unrelated removals. Around the March 19 FOMC statement, the 500 µs detector counts 587 qualifying clears per minute in the ten minutes beginning 13:00 CT, compared with 106 in the preceding ten minutes.

## Discussion
Three clocks shape the interpretation. Host timing establishes that storage layout reduces the cost of processing the same messages. Kernel timestamps show that an efficient handler can still wait tens or hundreds of microseconds before it runs. Exchange-time simulation shows that delays on this scale can change the availability and quality of simulated fills. A host p99 and a fixed end-to-end reaction delay have different endpoints and distributions. Substituting one for the other would not yield a defensible profit estimate.

**Scope of inference.** The selected windows span different activity regimes and most days cover only part of the session. Five timing runs describe the tested host, while aggregate execution results describe the selected panel and rules. A stronger economic test would replay a measured distribution of round-trip delays on held-out dates, track inventory and charge fees. A stronger systems test would pair receive and send timestamps on a physical link.

*Source: `engine/src/race_scan.cpp`, `engine/results/races/summary.json` and `reports/latency_races.md`.*

## Appendix: Reproduction record
The source archive identifies revision `08add73c9bf6`. The March 27 timing table was regenerated from per-run JSON. Running the latency and race aggregation scripts on daily outputs reproduced the stored Markdown and JSON summaries byte for byte. Full-session validation uses the saved scoring window through the final captured packet (15:19:59 CT). The project narrative labels the session 08:30–15:15. Raw CME packets, exchange schemas and the browser replay excerpt are omitted from the archive. Historical packet-level findings therefore use the project's recorded runs.

**Fresh execution check.** The C++20 replay executable processed 100 synthetic order additions and 2,000 size updates. All four variants retained 100 orders, matched 20,544 of 20,544 level checks, and reported zero framing errors and sequence gaps. This template-46 fixture exercises two-sided depth and updates. It includes no trades or deletions. The included [generator](reproduction/make_fixture.py) and [reproduction instructions](reproduction/README.md) provide the reproduction commands.

![New native-viewer screenshot from the running hash engine on the synthetic fixture. An offscreen OpenGL surface rendered the original UI panels and PNG capture routine. The trade panel has no prints because the fixture contains no trades.](figures/fixture.jpg)

*Figure 4. New native-viewer screenshot from the running hash engine on the synthetic fixture. An offscreen OpenGL surface rendered the original UI panels and PNG capture routine. The trade panel has no prints because the fixture contains no trades.*

## References
Aquilina, M., Budish, E., and O'Neill, P. (2022). Quantifying the High-Frequency Trading Arms Race. *Quarterly Journal of Economics*, 137(1), 493–564. [doi:10.1093/qje/qjab032](https://doi.org/10.1093/qje/qjab032).
