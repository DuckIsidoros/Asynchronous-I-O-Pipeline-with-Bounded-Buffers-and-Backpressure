#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

BIN="./build/pipeline"
TEST_DIR=$(mktemp -d)

trap 'rm -rf -- "$TEST_DIR"' EXIT

echo "=== Sequential Baseline Tests ==="

run_check() {
    local name="$1"
    local input="$2"
    local chunk_size="$3"
    local output="$TEST_DIR/output.bin"

    timeout -k 2s 30s "$BIN" \
        -S \
        -i "$input" \
        -o "$output" \
        -b "$chunk_size"

    python3 scripts/verify_checksum.py \
        "$input" "$output"

    echo "[PASS] $name"
}

# Test 1: Empty file
touch "$TEST_DIR/empty.bin"
run_check "Empty File" "$TEST_DIR/empty.bin" 65536

# Test 2: Small file
head -c 127 /dev/urandom > "$TEST_DIR/small.bin"
run_check "Small File" "$TEST_DIR/small.bin" 65536

# Test 3: Exact chunk boundary
head -c 65536 /dev/urandom > "$TEST_DIR/exact.bin"
run_check "Exact Chunk Boundary" "$TEST_DIR/exact.bin" 65536

# Test 4: Partial final chunk
head -c 350000 /dev/urandom > "$TEST_DIR/partial.bin"
run_check "Partial Final Chunk" "$TEST_DIR/partial.bin" 4096

# Test 5: Large file
python3 scripts/generate_data.py \
    --size-mb 100 \
    --output "$TEST_DIR/large.bin"

run_check "100 MiB Stress Test" "$TEST_DIR/large.bin" 65536

# Test 6: Standard input/output
timeout -k 2s 30s "$BIN" -S \
    < "$TEST_DIR/partial.bin" \
    > "$TEST_DIR/redirect.bin"

python3 scripts/verify_checksum.py \
    "$TEST_DIR/partial.bin" \
    "$TEST_DIR/redirect.bin"

echo "[PASS] Standard Input/Output"

# Test 7: Telemetry and egress delay
timeout -k 2s 30s "$BIN" \
    -S \
    -i "$TEST_DIR/partial.bin" \
    -o "$TEST_DIR/delayed.bin" \
    -b 4096 \
    -d 2000 \
    -m "$TEST_DIR/metrics.csv"

python3 scripts/verify_checksum.py \
    "$TEST_DIR/partial.bin" \
    "$TEST_DIR/delayed.bin"

test -s "$TEST_DIR/metrics.csv"

awk -F, '
    NF != 14 { exit 1 }
    NR == 2 && ($1 != 0 || $2 != 0 || $10 <= 0) { exit 1 }
    END { if (NR != 2) exit 1 }
' "$TEST_DIR/metrics.csv"

echo "[PASS] Telemetry and Egress Delay"

# Test 8: Conflicting modes
if timeout -k 2s 5s "$BIN" -S -M; then
    echo "[FAIL] Conflicting modes accepted"
    exit 1
else
    rc=$?
    test "$rc" -eq 1
fi

echo "[PASS] Conflicting Modes Rejected"

echo "=== All Sequential Tests Passed! ==="
