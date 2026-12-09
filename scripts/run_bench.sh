#!/usr/bin/env bash
# Run the full benchmark matrix against an ITCH file and print results.
#
#   scripts/run_bench.sh <itch-file> [runs=5]
#
# Stage 1 skeleton. Before trusting numbers (see docs/DESIGN.md, "Benchmarking
# methodology"): set the CPU governor to performance, pin threads, keep the file
# in page cache, and record compiler / CPU / kernel in README.md.
set -euo pipefail

FILE="${1:?usage: $0 <itch-file> [runs]}"
RUNS="${2:-5}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build/release/replay"

[[ -x "$BIN" ]] || { echo "build first: cmake --preset release && cmake --build --preset release"; exit 1; }

echo "# $(date -u +%FT%TZ)  file=$(basename "$FILE")  runs=$RUNS"
echo "# compiler: $(${CXX:-c++} --version | head -1)"
echo "# kernel:   $(uname -srm)"

for cfg in "baseline inline" "pooled inline" "fast inline" "fast threaded"; do
  set -- $cfg
  for ((i = 1; i <= RUNS; i++)); do
    echo "== book=$1 mode=$2 run=$i"
    "$BIN" "$FILE" --book "$1" --mode "$2" || true
  done
done
