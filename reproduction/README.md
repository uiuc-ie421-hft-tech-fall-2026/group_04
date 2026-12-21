# Reproducing TickScope

See the [final report](../FINAL_REPORT.md) for the experiments and results.

## Synthetic execution check
Run from the course repository root with Python 3 and a C++20 compiler. These commands were verified with the engine at `2fcc645`. The report records `08add73c9bf6` as the original source archive revision.

    python3 reproduction/make_fixture.py
    g++ -std=c++20 -O2 -DNDEBUG -Iengine/include engine/src/replay.cpp -o replay
    for b in baseline flat pool hash; do
      ./replay --book "$b" --validate 4916 --out "check-$b.json" fixture/20250327/test.slim
    done

Expected per book: 2,100 packets, 100 additions, 2,000 changes, 100 resting orders, 20,544 of 20,544 level checks matched. Timings on this input are host-dependent.

## Archive result regeneration
From the checkout root:

    python3 engine/tools/summarize.py engine/results/timing_*.json
    python3 engine/tools/latency_summary.py
    python3 engine/tools/race_summary.py

The final two commands regenerate summary.md and summary.json alongside the saved daily results. Historical packet-level replay requires the original course data. The main text shows the archived viewer on historical replay. The appendix shows a new screenshot on synthetic input.
