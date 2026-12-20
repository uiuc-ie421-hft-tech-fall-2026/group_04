#!/bin/bash
# Timer slack on Linux (no root needed): does prctl(PR_SET_TIMERSLACK, 1) remove the ~83 us
# lateness of a thread woken every 1 ms, and does it change a blocking receiver at recorded pace?
# Adds slack and pin_slack runs next to run_jitter.sh's none and pin runs (re-run here so all
# settings are measured together), then rewrites results/jitter/summary.md. About 6 minutes.
#   CPU=100 bash run_slack.sh
set -e
cd "$(dirname "$0")"
[ "$(uname)" = Linux ] || { echo "timer slack is Linux only"; exit 1; }
CXX=${CXX:-$(command -v clang++ || command -v g++)}
R=results/jitter
mkdir -p build $R
F=../data.nosync/slim/20250327/ch310_133000.slim
[ -f $F ] || { echo "missing $F"; exit 1; }
for p in net_send net_recv jitter; do $CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/$p.cpp -o build/$p -lpthread; done
CPU=${CPU:-64}
SCPU=${SCPU:-$((CPU + 2))}
SEND=""
taskset -c $SCPU true 2>/dev/null && SEND="taskset -c $SCPU"
echo ">> $(uname -sr), receive core $CPU, send core $SCPU; $(uptime | sed 's/.*load/load/')"
args() {
  case $1 in
    pin) echo "--rt none --cpu $CPU" ;;
    slack) echo "--rt slack" ;;
    pin_slack) echo "--rt slack --cpu $CPU" ;;
    *) echo "--rt none" ;;
  esac
}
echo ">> 1. wake every 1 ms (20 s each)"
for m in none pin slack pin_slack; do
  printf "   %-10s " $m
  build/jitter --test wake $(args $m) --seconds 20 --label wake_$m --out $R/wake_$m.json | cut -c1-260
done
echo ">> 2. net_recv, blocking, recorded pace 08:30:00-08:31:00 CT (60 s each)"
GROUP=239.255.31.10
for m in none pin slack pin_slack; do
  label=net_block_$m
  build/net_recv --group $GROUP --mode block $(args $m) --label $label --idle-exit 15 --out $R/$label.json $F >/dev/null 2>$R/$label.err &
  rx=$!
  sleep 1
  $SEND build/net_send --group $GROUP --speed 1 --max-seconds 60 $F > $R/$label.send.json
  wait $rx || true
  python3 - $R/$label.json <<'PYEOF'
import json, sys
j = json.load(open(sys.argv[1])); L = j["latency_ns"]
f = lambda k: " / ".join(f"{L[k][q]/1e3:.1f}" for q in ("p50", "p99", "p99.9"))
print(f"   {j['label']:<20} kernel->out {f('kernel_to_out'):<22} lost {j['lost_pct']:.3f}%  [{j['scheduling']}]")
PYEOF
done
python3 tools/jitter_summary.py > /dev/null
echo
echo "################ copy everything below ################"
cat $R/summary.md
