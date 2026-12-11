#!/usr/bin/env bash
# Configure, build and run the tests for one CMake preset.
#
#   scripts/test.sh [preset=debug] [--clean] [ctest args...]
#
# Presets: debug, release, asan, tsan (see CMakePresets.json).
# Compiler: uses $CXX / $CC if set, otherwise g++-12 / gcc-12 when installed
#           (the README asks for GCC >= 12), otherwise the system default.
#
# Examples:
#   scripts/test.sh                          # debug preset
#   scripts/test.sh asan                     # ASan + UBSan
#   scripts/test.sh debug --clean            # wipe build/debug first
#   scripts/test.sh debug -R itch_messages   # only tests matching a regex
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

PRESET="debug"
if [[ $# -gt 0 && "$1" != -* ]]; then
  PRESET="$1"
  shift
fi

CLEAN=0
CTEST_ARGS=()
for arg in "$@"; do
  if [[ "$arg" == "--clean" ]]; then
    CLEAN=1
  else
    CTEST_ARGS+=("$arg")
  fi
done

for tool in cmake ninja; do
  command -v "$tool" >/dev/null || { echo "missing: $tool (sudo apt install cmake ninja-build)"; exit 1; }
done

# Pick a compiler only if the caller did not.
if [[ -z "${CXX:-}" ]] && command -v g++-12 >/dev/null; then
  export CXX=g++-12
  export CC=gcc-12
fi
echo "# preset=$PRESET  compiler=$(${CXX:-c++} --version | head -1)"

BUILD_DIR="$ROOT/build/$PRESET"
if [[ "$CLEAN" == 1 ]]; then
  echo "# removing $BUILD_DIR"
  rm -rf "$BUILD_DIR"
fi

cmake --preset "$PRESET"
cmake --build --preset "$PRESET"
ctest --preset "$PRESET" --output-on-failure "${CTEST_ARGS[@]}"
