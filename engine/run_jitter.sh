#!/bin/bash
# #10 System jitter: how much the OS disturbs the engine's thread, and what the scheduling
# settings in include/tickscope/rt.hpp change. macOS and Linux.
#   1. jitter --test spin : gaps in a busy loop (what a spinning feed handler loses)
#   2. jitter --test wake : lateness of a thread woken every 1 ms (what a blocking receive pays)
#   3. net_recv at recorded pace (08:30:00-08:31:00 CT over loopback multicast), spin and
#      blocking receive, under each setting
# Settings
#   macOS: none (default), qos (QoS user-interactive), rt (+ real-time time-constraint policy)
#   Linux: none, pin (thread pinned to core $CPU, default 64), pin_rt (+ nice -20, SCHED_FIFO,
#          mlockall: refused without root, which the results then say). The sender is pinned to
#          core $SCPU (default 66) when taskset exists.
# Results: results/jitter/*.json and results/jitter/summary.md. About 8 minutes.
# For clean numbers: plug the Mac in, close heavy apps, leave it alone while it runs.
# Run from Terminal:  bash "<this folder>/run_jitter.sh"
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
CXX=${CXX:-$(command -v clang++ || command -v g++)}
R=results/jitter
mkdir -p build $R
SLIM=../data.nosync/slim/20250327
"$PY" tools/prep_slim.py ../data.nosync/raw/20250327/ch310_133000.slim.zst --out $SLIM >/dev/null
F=$SLIM/ch310_133000.slim
for p in net_send net_recv jitter; do $CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/$p.cpp -o build/$p -lpthread; done
echo ">> machine: $(sysctl -n machdep.cpu.brand_string 2>/dev/null || uname -m), $(uname -sr)"
[ "$(uname)" = Darwin ] && echo "   power: $(pmset -g batt 2>/dev/null | head -1)"

CPU=${CPU:-64}
SCPU=${SCPU:-66}
SEND=""
if [ "$(uname)" = Darwin ]; then
  SETTINGS="none qos rt"
else
  SETTINGS="none pin pin_rt"
  taskset -c $SCPU true 2>/dev/null && SEND="taskset -c $SCPU"
  echo "   receive core $CPU, send core ${SCPU}; load: $(uptime | sed 's/.*load/load/')"
fi
args() {   # setting -> scheduling arguments
  case $1 in
    pin) echo "--rt none --cpu $CPU" ;;
    pin_rt) echo "--rt rt --cpu $CPU" ;;
    *) echo "--rt $1" ;;
  esac
}

echo ">> 1-2. jitter of one thread (20 s each)"
for t in spin wake; do
  for m in $SETTINGS; do
    printf "   %-5s %-6s " $t $m
    build/jitter --test $t $(args $m) --seconds 20 --label ${t}_$m --out $R/${t}_$m.json | cut -c1-230
  done
done

GROUP=239.255.31.10
[ -f results/net/probe.json ] && grep -q '"group": "127.0.0.1"' results/net/probe.json && GROUP=127.0.0.1
echo ">> 3. net_recv at recorded pace, 08:30:00-08:31:00 CT (60 s each)"
for mode in spin block; do
  for m in $SETTINGS; do
    label=net_${mode}_$m
    build/net_recv --group $GROUP --mode $mode $(args $m) --label $label --idle-exit 15 --out $R/$label.json $F >/dev/null 2>$R/$label.err &
    rx=$!
    sleep 1
    $SEND build/net_send --group $GROUP --speed 1 --max-seconds 60 $F > $R/$label.send.json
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
