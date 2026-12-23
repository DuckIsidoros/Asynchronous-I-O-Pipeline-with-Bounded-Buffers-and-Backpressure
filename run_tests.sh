#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
./build.sh
ulimit -c 0
ulimit -v 3145728

BIN="./build/pipeline"
TEST_DIR=$(mktemp -d)


cleanup() {
    rm -rf -- "$TEST_DIR"
}
trap cleanup EXIT INT TERM

echo "=== Running End-to-End Pipeline Tests ==="

run_check() {
    local test_name="$1"
    local input_file="$2"
    local workers="$3"
    local q_cap="$4"
    local chunk_size="$5"

    local output_file="$TEST_DIR/out.bin"
    rm -f "$output_file"

    timeout -k 2s 30s "$BIN" -i "$input_file" -o "$output_file" -w "$workers" -q "$q_cap" -b "$chunk_size"

    local in_hash
    local out_hash
    in_hash=$(sha256sum "$input_file" | awk '{print $1}')
    out_hash=$(sha256sum "$output_file" | awk '{print $1}')

    if [ "$in_hash" = "$out_hash" ]; then
        echo "[PASS] $test_name (W=$workers, Q=$q_cap, B=$chunk_size, Size=$(stat -c%s "$input_file")B)"
    else
        echo "[FAIL] $test_name - SHA256 mismatch!"
        echo "  Input:  $in_hash"
        echo "  Output: $out_hash"
        exit 1
    fi
}

# Test 1: Empty file (0 bytes)
touch "$TEST_DIR/empty.bin"
run_check "Test 1: Empty File" "$TEST_DIR/empty.bin" 4 16 65536

# Test 2: Small payload (127 bytes < 1 chunk)
head -c 127 /dev/urandom > "$TEST_DIR/small.bin"
run_check "Test 2: Small File (< 1 chunk)" "$TEST_DIR/small.bin" 4 16 65536

# Test 3: Exact chunk boundary (65536 bytes)
head -c 65536 /dev/urandom > "$TEST_DIR/exact_chunk.bin"
run_check "Test 3: Exact 1-Chunk Boundary" "$TEST_DIR/exact_chunk.bin" 4 16 65536

# Test 4: Multiple chunks with odd byte length (350,000 bytes)
head -c 350000 /dev/urandom > "$TEST_DIR/multi_chunk.bin"
run_check "Test 4: Multi-chunk (W=1)" "$TEST_DIR/multi_chunk.bin" 1 8 4096
run_check "Test 4: Multi-chunk (W=2)" "$TEST_DIR/multi_chunk.bin" 2 4 4096
run_check "Test 4: Multi-chunk (W=4)" "$TEST_DIR/multi_chunk.bin" 4 16 8192
run_check "Test 4: Multi-chunk (W=8)" "$TEST_DIR/multi_chunk.bin" 8 32 16384

# Test 5: High backpressure test (Queue capacity = 2, large payload)
run_check "Test 5: Backpressure (Q=2)" "$TEST_DIR/multi_chunk.bin" 4 2 4096

# Test 6: Large 10MB binary file stress test
echo "Generating 10MB test file..."
head -c 10485760 /dev/urandom > "$TEST_DIR/large_10M.bin"
run_check "Test 6: 10MB Stress Test (W=4)" "$TEST_DIR/large_10M.bin" 4 16 65536
run_check "Test 6: 10MB Stress Test (W=8)" "$TEST_DIR/large_10M.bin" 8 8 32768

# Test 7: Stdin to Stdout pipeline redirection
pipe_out="$TEST_DIR/pipe_out.bin"
timeout -k 2s 30s "$BIN" -w 4 -q 8 -b 16384 < "$TEST_DIR/multi_chunk.bin" > "$pipe_out"
in_hash=$(sha256sum "$TEST_DIR/multi_chunk.bin" | awk '{print $1}')
out_hash=$(sha256sum "$pipe_out" | awk '{print $1}')
if [ "$in_hash" = "$out_hash" ]; then
    echo "[PASS] Test 7: Stdin -> Stdout Redirection"
else
    echo "[FAIL] Test 7: Redirection Hash mismatch!"
    exit 1
fi

# Test 8: Secondary I/O paradigm (mmap) with telemetry CSV export
mmap_csv="$TEST_DIR/mmap_telemetry.csv"
rm -f "$mmap_csv"

run_mmap_check() {
    local test_name="$1"
    local input_file="$2"
    local workers="$3"
    local q_cap="$4"
    local chunk_size="$5"

    local output_file="$TEST_DIR/mmap_out.bin"
    rm -f "$output_file"

    timeout -k 2s 30s "$BIN" -M -i "$input_file" -o "$output_file" -w "$workers" -q "$q_cap" -b "$chunk_size" -m "$mmap_csv"

    local in_hash
    local out_hash
    in_hash=$(sha256sum "$input_file" | awk '{print $1}')
    out_hash=$(sha256sum "$output_file" | awk '{print $1}')

    if [ "$in_hash" = "$out_hash" ]; then
        echo "[PASS] $test_name (W=$workers, Q=$q_cap, B=$chunk_size, Size=$(stat -c%s "$input_file")B)"
    else
        echo "[FAIL] $test_name - SHA256 mismatch!"
        exit 1
    fi
}

run_mmap_check "Test 8a: mmap Empty File" "$TEST_DIR/empty.bin" 4 16 65536
run_mmap_check "Test 8b: mmap Small File" "$TEST_DIR/small.bin" 4 16 65536
run_mmap_check "Test 8c: mmap Multi-chunk + Backpressure" "$TEST_DIR/multi_chunk.bin" 4 2 4096

if [ -s "$mmap_csv" ] && [ "$(wc -l < "$mmap_csv")" -eq 4 ]; then
    echo "[PASS] Test 8d: mmap Telemetry CSV Export ($(wc -l < "$mmap_csv") lines)"
else
    echo "[FAIL] Test 8d: mmap Telemetry CSV invalid or missing!"
    exit 1
fi

# Test 9: Adversarial mock injectors (-d egress delay, -E short-write/EINTR, -k SIGUSR1)
run_adv_check() {
    local test_name="$1"
    local extra_flags="$2"
    local input_file="$TEST_DIR/multi_chunk.bin"
    local output_file="$TEST_DIR/adv_out.bin"
    rm -f "$output_file"

    # shellcheck disable=SC2086
    timeout -k 2s 30s "$BIN" \
        -i "$input_file" \
        -o "$output_file" \
        -w 4 -q 4 -b 4096 $extra_flags

    local in_hash
    local out_hash
    in_hash=$(sha256sum "$input_file" | awk '{print $1}')
    out_hash=$(sha256sum "$output_file" | awk '{print $1}')

    if [ "$in_hash" = "$out_hash" ]; then
        echo "[PASS] $test_name ($extra_flags)"
    else
        echo "[FAIL] $test_name - SHA256 mismatch!"
        exit 1
    fi
}

run_adv_check "Test 9a: Synthetic Egress Delay" "-d 500"
run_adv_check "Test 9b: Mock EINTR + Short-Write" "-E"
run_adv_check "Test 9c: Deterministic SIGUSR1 Worker Termination" "-k 5"
run_adv_check "Test 9d: Combined Adversarial Faults" "-d 200 -E -k 5"

echo "=== All Pipeline Tests Passed Successfully! ==="
cleanup

echo "=== OS Project #11: Utility Tests ==="

TEST_DIR=$(mktemp -d)
trap 'rm -rf -- "$TEST_DIR"' EXIT INT TERM

INPUT="$TEST_DIR/input.bin"
OUTPUT="$TEST_DIR/output.bin"
SIDECAR="$INPUT.sha256"

echo "[1/7] Generating 10 MiB test data..."
python3 scripts/generate_data.py \
    --size-mb 10 --output "$INPUT"

echo "[2/7] Checking generated file and sidecar..."
test -f "$INPUT"
test -f "$SIDECAR"
test "$(stat -c %s "$INPUT")" -eq $((10 * 1024 * 1024))

echo "[3/7] Verifying sidecar..."
python3 scripts/verify_checksum.py \
    "$INPUT" --sidecar "$SIDECAR"

echo "[4/7] Verifying expected SHA-256 digest..."
HASH=$(sha256sum "$INPUT" | awk '{print $1}')

python3 scripts/verify_checksum.py \
    "$INPUT" --expected-sha256 "$HASH"

echo "[5/7] Testing identical files..."
cp "$INPUT" "$OUTPUT"

python3 scripts/verify_checksum.py "$INPUT" "$OUTPUT"

echo "[6/7] Testing corrupted output..."
printf 'X' >> "$OUTPUT"

if python3 scripts/verify_checksum.py "$INPUT" "$OUTPUT"; then
    echo "ERROR: Corrupted file was not detected!"
    exit 1
else
    echo "PASS: Corruption detected correctly."
fi

echo "[7/7] Testing invalid digest..."
INVALID_HASH=$(printf '%064d' 0)

if python3 scripts/verify_checksum.py \
    "$INPUT" --expected-sha256 "$INVALID_HASH"; then
    echo "ERROR: Invalid digest was accepted!"
    exit 1
else
    echo "PASS: Invalid digest rejected."
fi

echo "=== All utility tests passed! ==="
echo "=== Running Sequential Baseline Tests ==="
bash scripts/test_sequential.sh
bash scripts/test_latency.sh
bash scripts/test_queue_trace.sh
bash scripts/test_invalid_input.sh
