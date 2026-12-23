#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export LC_ALL=C

mkdir -p results

RESULT_DIR=$(mktemp -d results/buffer_bloat.XXXXXX)
TEST_DIR=$(mktemp -d)

trap 'rm -rf -- "$TEST_DIR"' EXIT

head -c 104857600 /dev/urandom > "$TEST_DIR/input.bin"

TIMEFORMAT='%R'

for TRIAL in 1 2 3 4 5; do

    # Alternate execution order
    if (( TRIAL % 2 == 1 )); then
        CAPACITIES=(2 512)
    else
        CAPACITIES=(512 2)
    fi

    for K in "${CAPACITIES[@]}"; do

        echo "========== Trial $TRIAL | K=$K =========="

        PREFIX="$RESULT_DIR/K${K}_trial${TRIAL}"

        {
            time timeout -k 2s 30s ./build/pipeline \
                -i "$TEST_DIR/input.bin" \
                -o "$TEST_DIR/output.bin" \
                -w 4 \
                -q "$K" \
                -b 65536 \
                -d 1000 \
                -m "${PREFIX}_metrics.csv" \
                -l "${PREFIX}_latency.csv" \
                2> "${PREFIX}_stderr.log"

        } 2> "${PREFIX}_time.txt"

        python3 scripts/verify_checksum.py \
            "$TEST_DIR/input.bin" \
            "$TEST_DIR/output.bin"

        python3 scripts/analyze_latency.py \
            "${PREFIX}_latency.csv" \
            --expected 1600 \
            | tee "${PREFIX}_analysis.txt"

    done
done

echo "ALL BUFFER BLOAT TRIALS PASSED"
echo "Results saved in: $RESULT_DIR"
