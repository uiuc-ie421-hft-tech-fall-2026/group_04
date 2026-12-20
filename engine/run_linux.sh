#!/bin/bash
# #10b on a Linux machine without root (e.g. the course VM): every measurement of the Mac runs,
# repeated on Linux/x86 (rdtsc timing), with the benchmark pinned to one core.
#   1. run_bench.sh   validation of all books + back-to-back and x20 timing   (~8 min)
#   2. run_stress.sh  latency vs offered load                                  (~6 min)
#   3. run_net.sh     UDP multicast feed on loopback, spin vs blocking         (~7 min)
#   4. run_jitter.sh  OS jitter: default vs pinned (vs SCHED_FIFO if allowed)  (~8 min)
# Core choice: CPU=64 by default (pick an idle one on a shared machine: see `top`, press 1).
# At the end every summary is printed: copy the terminal text back.
#   bash run_linux.sh            or    CPU=100 bash run_linux.sh
set -e
cd "$(dirname "$0")"
export CPU=${CPU:-64}
export SCPU=${SCPU:-$((CPU + 2))}
command -v clang++ >/dev/null || export CXX=${CXX:-g++}
T=""
taskset -c $CPU true 2>/dev/null && T="taskset -c $CPU"
echo "== machine"
echo "   $(uname -sr), $(nproc) cpus, $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | xargs)"
echo "   clocksource $(cat /sys/devices/system/clocksource/clocksource0/current_clocksource 2>/dev/null), $(uptime | sed 's/.*load/load/')"
echo "   compiler $($CXX --version | head -1), benchmark core $CPU"
echo "== 1. bench";  $T bash run_bench.sh
echo "== 2. stress"; $T bash run_stress.sh
echo "== 3. net";    bash run_net.sh
echo "== 4. jitter"; bash run_jitter.sh
echo
echo "################ copy everything below ################"
for f in results/summary.md results/stress_summary.md results/net/summary.md results/jitter/summary.md; do
  echo; echo "=== $f"; cat "$f"
done
