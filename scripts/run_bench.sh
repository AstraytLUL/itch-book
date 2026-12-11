#!/usr/bin/env bash
# Run the benchmark matrix against an ITCH file and print the median throughput per config.
#
#   scripts/run_bench.sh <itch-file> [runs=5] [cpus=2,4]
#
# Before trusting numbers (see docs/DESIGN.md, "Benchmarking methodology"): keep the file on a
# native Linux filesystem (not /mnt/c), have it in page cache (the first run warms it), use a
# release build, close other heavy programs, and record compiler / CPU / kernel in README.md.
# Throughput is wall-clock for parse + book update, with the file already mapped.
set -euo pipefail

FILE="${1:?usage: $0 <itch-file> [runs] [cpus]}"
RUNS="${2:-5}"
CPUS="${3:-2,4}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build/release/replay"

[[ -x "$BIN" ]] || { echo "build first: cmake --preset release && cmake --build --preset release"; exit 1; }

echo "# $(date -u +%FT%TZ)  file=$FILE  runs=$RUNS  cpus=$CPUS"
echo "# compiler: $(grep -m1 CMAKE_CXX_COMPILER: "$ROOT/build/release/CMakeCache.txt" | cut -d= -f2)"
echo "# cpu:      $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | xargs)"
echo "# kernel:   $(uname -srm)"

# Prints "median_seconds median_Mmsgs" for one configuration.
bench() {
  local book="$1" mode="$2" times=()
  for ((i = 1; i <= RUNS; i++)); do
    times+=("$("$BIN" "$FILE" --book "$book" --mode "$mode" --cpus "$CPUS" | awk '/^time/ {print $2}')")
  done
  printf '%s\n' "${times[@]}" | sort -n | awk -v n="$RUNS" -v msgs="$MSGS" '
    {t[NR]=$1} END {m=t[int((n+1)/2)]; printf "median %.3f s  (%.1f M msgs/s)   min %.3f  max %.3f\n", m, msgs/m/1e6, t[1], t[n]}'
}

MSGS="$("$BIN" "$FILE" --book count | awk '/^messages/ {print $2}')"
echo "# messages: $MSGS"
for cfg in "count inline" "baseline inline" "baseline threaded" "fast inline" "fast threaded"; do
  set -- $cfg
  printf '%-10s %-9s ' "$1" "$2"
  bench "$1" "$2"
done
