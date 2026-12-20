#!/bin/bash
# #10 System jitter on this Mac: how much the OS disturbs the engine's thread, and what the
# scheduling settings in include/tickscope/rt.hpp change.
#   1. jitter --test spin : gaps in a busy loop (what a spinning feed handler loses)
#   2. jitter --test wake : lateness of a thread woken every 1 ms (what a blocking receive pays)
#   3. net_recv at recorded pace (08:30:00-08:31:00 CT over loopback multicast), spin and
#      blocking receive, under each setting
# Settings: none (default), qos (QoS user-interactive), rt (+ real-time time-constraint policy).
# Results: results/jitter/*.json and results/jitter/summary.md. About 8 minutes.
# For clean numbers: plug the Mac in, close heavy apps, leave it alone while it runs.
# Run from Terminal:  bash "<this folder>/run_jitter.sh"
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
CXX=${CXX:-clang++}
R=results/jitter
mkdir -p build $R
SLIM=../data.nosync/slim/20250327
"$PY" tools/prep_slim.py ../data.nosync/raw/20250327/ch310_133000.slim.zst --out $SLIM >/dev/null
F=$SLIM/ch310_133000.slim
for p in net_send net_recv jitter; do $CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/$p.cpp -o build/$p -lpthread; done
echo ">> machine: $(sysctl -n machdep.cpu.brand_string 2>/dev/null || uname -m), $(uname -sr)"
[ "$(uname)" = Darwin ] && echo "   power: $(pmset -g batt 2>/dev/null | head -1)"

echo ">> 1-2. jitter of one thread (20 s each)"
for t in spin wake; do
  for m in none qos rt; do
    printf "   %-5s %-5s " $t $m
    build/jitter --test $t --rt $m --seconds 20 --label ${t}_$m --out $R/${t}_$m.json | cut -c1-230
  done
done

GROUP=239.255.31.10
[ -f results/net/probe.json ] && grep -q '"group": "127.0.0.1"' results/net/probe.json && GROUP=127.0.0.1
echo ">> 3. net_recv at recorded pace, 08:30:00-08:31:00 CT (60 s each)"
for mode in spin block; do
  for m in none qos rt; do
    label=net_${mode}_$m
    build/net_recv --group $GROUP --mode $mode --rt $m --label $label --idle-exit 15 --out $R/$label.json $F >/dev/null 2>$R/$label.err &
    rx=$!
    sleep 1
    build/net_send --group $GROUP --speed 1 --max-seconds 60 $F > $R/$label.send.json
    wait $rx || true
    "$PY" - $R/$label.json <<'PYEOF'
import json, sys
j = json.load(open(sys.argv[1])); L = j["latency_ns"]
f = lambda k: " / ".join(f"{L[k][q]/1e3:.1f}" for q in ("p50", "p99", "p99.9"))
print(f"   {j['label']:<16} kernel->engine {f('0b_kernel_to_engine'):<22} engine {f('engine_2_to_7'):<18} lost {j['lost_pct']:.3f}%  [{j['scheduling']}]")
PYEOF
  done
done
"$PY" tools/jitter_summary.py
