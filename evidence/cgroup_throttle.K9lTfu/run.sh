#!/usr/bin/env bash
set -euo pipefail

REPO="$1"
INPUT="$2"
OUTPUT="$3"
RESULT="$4"
MODE="$5"

CGROUP=$(cut -d: -f3 /proc/self/cgroup)
CG="/sys/fs/cgroup$CGROUP"

echo "=== $MODE ==="
echo "I/O limit:"
cat "$CG/io.max"

/usr/bin/time -v \
    "$REPO/build/pipeline" \
    -i "$INPUT" \
    -o "$OUTPUT" \
    -w 4 -q 8 -b 65536 \
    -m "$RESULT/${MODE}_metrics.csv" \
    -t "$RESULT/${MODE}_queue.csv"

python3 -c 'import os,sys; f=open(sys.argv[1],"rb+"); os.fsync(f.fileno())' "$OUTPUT"

cat "$CG/io.stat"

IN_HASH=$(sha256sum "$INPUT" | awk '{print $1}')
OUT_HASH=$(sha256sum "$OUTPUT" | awk '{print $1}')

test "$IN_HASH" = "$OUT_HASH"
echo "PASS: SHA-256 integrity"
