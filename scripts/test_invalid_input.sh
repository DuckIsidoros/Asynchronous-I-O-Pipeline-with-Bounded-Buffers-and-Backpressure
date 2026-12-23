#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

ulimit -c 0
ulimit -v 3145728

TEST_DIR=$(mktemp -d)
trap 'rm -rf -- "$TEST_DIR"' EXIT

for FLAG in -w -q -b; do
    for VALUE in -1 0 abc 1.5 18446744073709551616; do

        if timeout -k 2s 5s ./build/pipeline \
            "$FLAG" "$VALUE" \
            </dev/null >/dev/null \
            2>"$TEST_DIR/error.log"; then

            echo "[FAIL] Accepted: $FLAG $VALUE"
            exit 1
        else
            RC=$?
        fi

        if [ "$RC" -ne 1 ]; then
            echo "[FAIL] $FLAG $VALUE returned $RC"
            exit 1
        fi

        grep -Fq "Error: invalid value for $FLAG:" \
            "$TEST_DIR/error.log"

        echo "[PASS] $FLAG $VALUE"

    done
done

echo "ALL 15 INVALID INPUT TESTS PASSED"
