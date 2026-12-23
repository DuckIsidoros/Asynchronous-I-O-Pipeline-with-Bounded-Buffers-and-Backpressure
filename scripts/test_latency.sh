#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

TEST_DIR=$(mktemp -d)
trap 'rm -rf -- "$TEST_DIR"' EXIT

SIZE=10485760
BLOCK=4096
EXPECTED=$(( (SIZE + BLOCK - 1) / BLOCK ))

head -c "$SIZE" /dev/urandom > "$TEST_DIR/input.bin"

for MODE in sequential posix mmap; do

    echo ""
    echo "========== $MODE =========="

    FLAGS=()

    case "$MODE" in
        sequential) FLAGS=(-S) ;;
        posix) FLAGS=() ;;
        mmap) FLAGS=(-M) ;;
    esac

    timeout -k 2s 30s ./build/pipeline \
        "${FLAGS[@]}" \
        -i "$TEST_DIR/input.bin" \
        -o "$TEST_DIR/$MODE.bin" \
        -w 4 \
        -q 16 \
        -b "$BLOCK" \
        -l "$TEST_DIR/$MODE.csv"

    python3 scripts/verify_checksum.py \
        "$TEST_DIR/input.bin" \
        "$TEST_DIR/$MODE.bin"

    python3 scripts/analyze_latency.py \
        "$TEST_DIR/$MODE.csv" \
        --expected "$EXPECTED"

    echo "PASS: $MODE"

done

echo ""
echo "ALL LATENCY TESTS PASSED"
