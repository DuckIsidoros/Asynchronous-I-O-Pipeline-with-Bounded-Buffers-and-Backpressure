# Remaining Evidence Capture Guide

The parametric CSVs and charts are already in `evidence/`. Run only these three checks on Linux / Ubuntu 24.04 (from `source_code/`):

## 1. Fresh VMware Ubuntu 24.04 VM Reproduction

```bash
make clean && make all
# If run_tests.sh/build.sh have CRLF endings on the fresh VM, strip \r once first:
sed -i 's/\r$//' build.sh run_tests.sh scripts/*.sh
bash run_tests.sh
```

**Collect:**
- Full terminal output showing `make clean && make all` succeeds with zero warnings/errors.
- All `[PASS]` lines from `run_tests.sh` (confirming single-command execution with no undocumented manual fixes).
- Proof of temp artifact cleanup (no leftover temp files/dirs after exit).
- VM details in one line (`uname -a`, Ubuntu 24.04, vCPU/RAM).

## 2. Adversarial Outputs & Optional Multi-GB Checksum

Use a small file (**10 MB**) for adversarial tests (`-E` slices writes to 64 bytes, so do **not** run `-E` on 1 GiB+).

```bash
BIN=./build/pipeline
T=$(mktemp -d)
python3 scripts/generate_data.py --size-mb 10 --output "$T/in.bin"

# Mock EINTR + short-write (-E)
"$BIN" -i "$T/in.bin" -o "$T/out_e.bin" -w 4 -q 4 -b 65536 -E
sha256sum "$T/in.bin" "$T/out_e.bin"

# Multi-worker SIGUSR1 failover (-k 10, W=4 -> expect exit 0 + matching SHA-256)
"$BIN" -i "$T/in.bin" -o "$T/out_k.bin" -w 4 -q 4 -b 65536 -k 10
echo "exit=$?"
sha256sum "$T/in.bin" "$T/out_k.bin"

# Single-worker SIGUSR1 abort (-k 2, W=1 -> expect exit 1)
"$BIN" -i "$T/in.bin" -o "$T/out_abort.bin" -w 1 -q 4 -b 65536 -k 2
echo "exit=$?"

# Optional: multi-GB integrity proof (run WITHOUT -E)
python3 scripts/generate_data.py --size-mb 1024 --output "$T/in_1g.bin"
"$BIN" -i "$T/in_1g.bin" -o "$T/out_1g.bin" -w 4 -q 16 -b 65536
sha256sum "$T/in_1g.bin" "$T/out_1g.bin"

rm -rf -- "$T"
```

**Collect:**
- Stdout/stderr for each run (including telemetry summary printed to stderr and `"Pipeline aborted by worker signal"` on `-w 1 -k 2`).
- Exit codes (`0` for `-E` and `-k 10, W=4`; `1` for `-w 1 -k 2`).
- Matching `sha256sum` pairs for input vs. output (for `-E`, `-k 10`, and optional 1 GiB run).

## 3. Kernel Trace (`strace`) Excerpt

```bash
T=$(mktemp -d)
head -c 262144 /dev/urandom > "$T/small.bin"

strace -f -e trace=read,write,mmap,munmap,msync \
  ./build/pipeline -i "$T/small.bin" -o "$T/out_rw.bin" -w 4 -q 4 -b 65536 2>&1 | head -n 40

strace -f -e trace=mmap,munmap,msync \
  ./build/pipeline -M -i "$T/small.bin" -o "$T/out_mmap.bin" -w 4 -q 4 -b 65536 2>&1 | head -n 40

rm -rf -- "$T"
```

**Collect:**
- First ~40 lines of `strace` for concurrent `read`/`write` mode (showing `read`/`write` syscall calls).
- First ~40 lines of `strace` for `-M` (`mmap`) mode (showing `mmap`, `msync`, and `munmap` calls).
- Optionally, one `strace` line showing an `EINTR` or short `write` retry under `-E`.
