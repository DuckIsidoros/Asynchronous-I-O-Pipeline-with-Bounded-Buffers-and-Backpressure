# Remaining Evidence Capture Guide

The parametric CSVs and charts are already in `evidence/`. Run only these two checks on a clean Linux / Ubuntu VM (from `source_code/`):

## 1. Clean VM Reproduction -> `evidence/clean_vm_repro.txt`

```bash
uname -a
nproc
free -h
make clean && make all
bash run_tests.sh
```

**Collect:**
- VM details (`uname -a`, vCPU, RAM).
- Full `make clean && make all` output (0 warnings/errors).
- All `[PASS]` lines from `bash run_tests.sh`.

## 2. Adversarial Runs (10 MB input) -> `evidence/adversarial_runs.txt`

Use a small file (**10 MB**) because `-E` slices writes to 64 bytes.

```bash
BIN=./build/pipeline
T=$(mktemp -d)
python3 scripts/generate_data.py --size-mb 10 --output "$T/in.bin"

# Mock EINTR + short-write (-E -> expect exit 0 + matching SHA-256)
"$BIN" -i "$T/in.bin" -o "$T/out_e.bin" -w 4 -q 4 -b 65536 -E
echo "exit=$?"
sha256sum "$T/in.bin" "$T/out_e.bin"

# Multi-worker SIGUSR1 failover (-k 10, W=4 -> expect exit 0 + matching SHA-256)
"$BIN" -i "$T/in.bin" -o "$T/out_k.bin" -w 4 -q 4 -b 65536 -k 10
echo "exit=$?"
sha256sum "$T/in.bin" "$T/out_k.bin"

# Single-worker SIGUSR1 abort (-k 2, W=1 -> expect exit 1)
"$BIN" -i "$T/in.bin" -o "$T/out_abort.bin" -w 1 -q 4 -b 65536 -k 2
echo "exit=$?"

rm -rf -- "$T"
```

**Collect:**
- Stdout/stderr for each run (including stderr telemetry and `"Pipeline aborted by worker signal"` on `-w 1 -k 2`).
- Exit codes (`0` for `-E` and `-k 10, W=4`; `1` for `-w 1 -k 2`).
- Matching `sha256sum` pairs for `-E` and `-k 10, W=4`.
