#!/bin/bash
# Research question 2: what is speed worth? (src/latency_sim.cpp)
# Replays every captured day in exchange time and runs each strategy at 12 reaction latencies
# (0 to 100 ms). Streams the .slim.zst slices through zstd, so nothing is decompressed to disk.
# Results: results/latency/<day>.json, results/latency/summary.{md,json}. About 2 minutes.
#   bash run_latency.sh
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
CXX=${CXX:-$(command -v clang++ || command -v g++)}
command -v zstd >/dev/null || { echo "needs the zstd command (brew install zstd)"; exit 1; }
R=results/latency
mkdir -p build $R
$CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/latency_sim.cpp -o build/latency_sim
for d in ../data.nosync/raw/2*; do
  day=$(basename "$d")
  [ "$day" = 20250202 ] && continue          # Sunday-evening open only: too thin
  printf "   %s  " "$day"
  zstd -dc "$d"/ch310_*.slim.zst | build/latency_sim --day "$day" --out $R/$day.json 2>/dev/null
  "$PY" -c "import json,sys; j=json.load(open(sys.argv[1])); print(f\"{j['hours']:.2f} h, front {j['front_security']}, gaps {j['sequence_gaps']}\")" $R/$day.json
done
"$PY" tools/latency_summary.py
