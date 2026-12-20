#!/bin/bash
# Extended validation (reports/validation_extended.md):
#   1. 2025-03-27 with warm-up: replay from 16:00 CT the day before (daily halt, pre-open, 17:00 open)
#      and score 08:30-09:00 CT from different start points, then the whole session warm vs cold
#   2. every captured day, cold start, every security (outrights and calendar spreads)
# Needs data.nosync/raw/<day>/ch310_*.slim.zst (tools/fetch_es.py) and, for step 1,
# data.nosync/warmup/20250327/ES.*.slim.zst (tools/fetch_warmup.command).
# Each day is decompressed to a temporary folder, validated, and the folder deleted again.
# Run from Terminal:  bash "<this folder>/run_validate.sh"
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
CXX=${CXX:-$(command -v clang++ || command -v g++)}
R=results/validation
TMP=../data.nosync/tmp_validate
mkdir -p build $R
$CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/validate.cpp -o build/validate

prep() {   # $1 day: decompress its slices (and warm-up hours) into $TMP/$1/{m,w}
  rm -rf "$TMP/$1"
  "$PY" tools/prep_slim.py ../data.nosync/raw/$1/ch310_*.slim.zst --out "$TMP/$1/m" >/dev/null
  if ls ../data.nosync/warmup/$1/ES.*.slim.zst >/dev/null 2>&1; then
    "$PY" tools/prep_slim.py ../data.nosync/warmup/$1/ES.*.slim.zst --out "$TMP/$1/w" >/dev/null
  fi
}

D=20250327
if ls ../data.nosync/warmup/$D/ES.*.slim.zst >/dev/null 2>&1; then
  echo ">> $D: how far back the replay must start (scored 08:30-09:00 CT, ESM5 = 4916)"
  prep $D
  W="$TMP/$D/w"; M="$TMP/$D/m"
  for b in 2025-03-26T21:00 2025-03-26T21:45 2025-03-26T22:00 2025-03-26T22:05 2025-03-27T02:00 \
           2025-03-27T07:00 2025-03-27T12:00 2025-03-27T13:00 2025-03-27T13:20 2025-03-27T13:30; do
    printf "   start %s UTC  " $b
    build/validate --front 4916 --begin $b --from 2025-03-27T13:30 --to 2025-03-27T14:00 --bucket 30 \
      --out $R/start_${b//:/}.json $W/*.slim $M/ch310_13*.slim
  done
  echo ">> $D: whole session, warm vs cold (every book version must agree)"
  for book in baseline flat pool hash; do
    printf "   warm %-8s " $book
    build/validate --book $book --front 4916 --from 2025-03-27T13:30 --bucket 30 --out $R/${D}_warm.json $W/*.slim $M/*.slim
  done
  printf "   cold          "
  build/validate --front 4916 --bucket 30 --out $R/${D}_cold.json $M/*.slim
  rm -rf "$TMP/$D"
else
  echo ">> no warm-up data for $D: run tools/fetch_warmup.command first (step 1 skipped)"
fi

echo ">> every captured day, cold start, every security"
for dir in ../data.nosync/raw/2025*; do
  d=$(basename $dir)
  [ "$d" = 20250327 ] && [ -f $R/${d}_cold.json ] && continue
  ls $dir/ch310_*.slim.zst >/dev/null 2>&1 || continue
  prep $d
  printf "   %s  " $d
  build/validate --bucket 30 --out $R/${d}_cold.json "$TMP/$d"/m/*.slim
  rm -rf "$TMP/$d"
done
rmdir "$TMP" 2>/dev/null || true
"$PY" tools/validation_summary.py
