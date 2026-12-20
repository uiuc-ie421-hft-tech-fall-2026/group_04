#!/bin/bash
# #9 Real network receive: the captured 2025-03-27 08:30 CT packets are sent as UDP multicast on
# this machine (loopback, TTL 0, nothing leaves the Mac) and the engine receives them from a socket.
# Measures, per packet: send -> kernel, kernel -> engine, the engine's stages, and kernel -> out;
# counts lost datagrams. Results: results/net/*.json and results/net/summary.md
#   1. recorded pace (x1), first 2 minutes of the open: spin vs blocking receive
#   2. faster and faster (x10 ... as fast as possible): where queueing and losses start
#   3. as fast as possible with a small socket buffer: what a burst does to a default setup
# Run from Terminal:  bash "<this folder>/run_net.sh"      (about 7 minutes)
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
CXX=${CXX:-$(command -v clang++ || command -v g++)}
R=results/net
mkdir -p build $R
SLIM=../data.nosync/slim/20250327
"$PY" tools/prep_slim.py ../data.nosync/raw/20250327/ch310_133000.slim.zst --out $SLIM >/dev/null
F=$SLIM/ch310_133000.slim
for p in net_send net_recv; do $CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/$p.cpp -o build/$p -lpthread; done

GROUP=239.255.31.10
IFACE=127.0.0.1
echo ">> machine: $(sysctl -n machdep.cpu.brand_string 2>/dev/null || uname -m), $(uname -sr)"
[ "$(uname)" = Darwin ] && echo "   kern.ipc.maxsockbuf = $(sysctl -n kern.ipc.maxsockbuf)"

# one scenario: label mode speed seconds rcvbuf
run() {
  local label=$1 mode=$2 speed=$3 secs=$4 buf=$5
  build/net_recv --group $GROUP --iface $IFACE --mode $mode --rcvbuf $buf --label "$label" --idle-exit 15 \
    --out $R/$label.json $F > /dev/null 2> $R/$label.err &
  local rx=$!
  sleep 1
  local tx
  tx=$(build/net_send --group $GROUP --iface $IFACE --speed $speed --max-seconds $secs $F)
  wait $rx || true
  echo "$tx" > $R/$label.send.json
  "$PY" - "$R/$label.json" <<'EOF'
import json, sys
j = json.load(open(sys.argv[1])); L = j["latency_ns"]
print(f"   {j['label']:<22} packets {j['packets']:>8,}  lost {j['lost_pct']:6.3f}%   "
      f"kernel->engine p50 {L['0b_kernel_to_engine']['p50']/1e3:7.2f} us  p99 {L['0b_kernel_to_engine']['p99']/1e3:8.2f} us   "
      f"kernel->out p50 {L['kernel_to_out']['p50']/1e3:7.2f} us  p99 {L['kernel_to_out']['p99']/1e3:8.2f} us")
EOF
}

echo ">> probe: does multicast on loopback work here?"
run probe spin 10 5 8388608
if ! grep -q '"packets": [1-9]' $R/probe.json; then
  echo "   no multicast delivery on loopback: using unicast 127.0.0.1 instead"
  GROUP=127.0.0.1
  run probe spin 10 5 8388608
fi

echo ">> 1. recorded pace, 08:30:00-08:32:00 CT"
run x1_spin  spin  1 120 8388608
run x1_block block 1 120 8388608

echo ">> 2. faster: where queueing and losses start (10-minute file)"
for s in 10 100 1000 0; do
  l=x$s; [ $s = 0 ] && l=max
  run ${l}_spin  spin  $s 600 8388608
  run ${l}_block block $s 600 8388608
done

echo ">> 3. as fast as possible, small socket buffer (256 KB)"
run max_spin_256k  spin  0 600 262144
run max_block_256k block 0 600 262144

"$PY" tools/net_summary.py
