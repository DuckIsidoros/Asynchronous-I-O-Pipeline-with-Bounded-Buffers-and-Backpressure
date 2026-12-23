#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

TEST_DIR=$(mktemp -d)
trap 'rm -rf -- "$TEST_DIR"' EXIT

head -c 10485760 /dev/urandom > "$TEST_DIR/input.bin"

for MODE in posix mmap; do

    echo "========== $MODE =========="

    FLAGS=()

    if [ "$MODE" = "mmap" ]; then
        FLAGS=(-M)
    fi

    timeout -k 2s 30s ./build/pipeline \
        "${FLAGS[@]}" \
        -i "$TEST_DIR/input.bin" \
        -o "$TEST_DIR/$MODE.bin" \
        -w 4 \
        -q 2 \
        -b 4096 \
        -d 1000 \
        -t "$TEST_DIR/$MODE.csv"

    python3 scripts/verify_checksum.py \
        "$TEST_DIR/input.bin" \
        "$TEST_DIR/$MODE.bin"

    awk -F, '
        NR == 1 {
            if ($0 != "elapsed_ns,q1_occupancy,q2_occupancy,q1_capacity,q2_capacity")
                bad = 1
        }
        NR > 1 {
            if (NF != 5 || $2 < 0 || $2 > 2 ||
                $3 < 0 || $3 > 2 || $4 != 2 || $5 != 2)
                bad = 1

            if (NR == 2 && ($2 != 0 || $3 != 0))
                bad = 1

            if (NR > 2 && $1 < previous)
                bad = 1

            previous = $1
        }
        END {
            if (bad || NR < 3 || $2 != 0 || $3 != 0)
                exit 1

            print "PASS: Queue trace validation"
            print "Samples:", NR - 1
        }
    ' "$TEST_DIR/$MODE.csv"

    echo "[PASS] $MODE queue tracing"

done

# Sequential mode must reject queue tracing
if timeout -k 2s 5s ./build/pipeline \
    -S \
    -i "$TEST_DIR/input.bin" \
    -o "$TEST_DIR/sequential.bin" \
    -t "$TEST_DIR/sequential.csv"; then

    echo "[FAIL] Sequential mode accepted queue tracing"
    exit 1
else
    rc=$?
    test "$rc" -eq 1
fi

echo "[PASS] Sequential mode rejects queue tracing"

echo "ALL QUEUE TRACE TESTS PASSED"
