#!/usr/bin/env bash
# Download a NASDAQ TotalView-ITCH 5.0 sample day into data/.
#
#   scripts/download_sample.sh [FILE] [--decompress]
#
# FILE defaults to $ITCH_SAMPLE_FILE or 01302019.NASDAQ_ITCH50.gz. Browse the
# directory below for other days and record the exact file used in README.md.
# Files are several GB uncompressed.
set -euo pipefail

BASE_URL="${ITCH_BASE_URL:-https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH}"
FILE="${ITCH_SAMPLE_FILE:-01302019.NASDAQ_ITCH50.gz}"
DECOMPRESS=0

for arg in "$@"; do
  case "$arg" in
    --decompress) DECOMPRESS=1 ;;
    -h|--help) sed -n '2,8p' "$0"; exit 0 ;;
    *) FILE="$arg" ;;
  esac
done

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DATA="$ROOT/data"
mkdir -p "$DATA"

if [[ -f "$DATA/$FILE" ]]; then
  echo "already present: $DATA/$FILE"
else
  echo "downloading $BASE_URL/$FILE"
  curl -fL --retry 3 -C - -o "$DATA/$FILE.part" "$BASE_URL/$FILE"
  mv "$DATA/$FILE.part" "$DATA/$FILE"
fi

if [[ "$DECOMPRESS" == 1 && "$FILE" == *.gz ]]; then
  OUT="$DATA/${FILE%.gz}"
  if [[ -f "$OUT" ]]; then
    echo "already decompressed: $OUT"
  else
    echo "decompressing to $OUT"
    gunzip -k -c "$DATA/$FILE" > "$OUT.part"
    mv "$OUT.part" "$OUT"
  fi
fi

ls -lh "$DATA"
