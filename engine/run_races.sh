#!/bin/bash
# Research question 3: latency races (src/race_scan.cpp). Streams every captured day through zstd.
# Results: results/races/<day>.json and results/races/summary.{md,json}. About 1 minute.
#   bash run_races.sh
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
CXX=${CXX:-$(command -v clang++ || command -v g++)}
command -v zstd >/dev/null || { echo "needs the zstd command (brew install zstd)"; exit 1; }
R=results/races
mkdir -p build $R
$CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/race_scan.cpp -o build/race_scan
for d in ../data.nosync/raw/2*; do
  day=$(basename "$d")
  [ "$day" = 20250202 ] && continue
  printf "   %s  " "$day"
  zstd -dc "$d"/ch310_*.slim.zst | build/race_scan --day "$day" --out $R/$day.json
  "$PY" -c "import json,sys; j=json.load(open(sys.argv[1])); w=j['windows'][1]; print(f\"{j['hours']:.2f} h, {w['races']:,} races (500 us), gaps {j['sequence_gaps']}\")" $R/$day.json
done
"$PY" tools/race_summary.py
