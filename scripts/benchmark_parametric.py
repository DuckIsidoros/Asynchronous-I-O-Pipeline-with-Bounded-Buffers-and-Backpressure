import argparse
import csv
import itertools
import math
import random
import resource
import shutil
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

BIN = "./build/pipeline"

SIZE_MIB = 512
TRIALS = 3
TIMEOUT = 60

CAPACITIES = [2, 16, 64, 512]
WORKERS = [1, 2, 4, 8, 16]
BLOCK_SIZES = [4096, 65536, 1048576]

MODES = {
    "posix": [],
    "mmap": ["-M"]
}


def set_limits():
    memory_limit = 3 * 1024**3
    resource.setrlimit(
        resource.RLIMIT_AS,
        (memory_limit, memory_limit)
    )


def percentile(values, p):
    if not values:
        raise ValueError("Cannot compute percentile of empty sequence")
    index = math.ceil(p / 100 * len(values)) - 1
    return values[index]


def analyze_latency(path, expected):
    sequence_ids = []
    values = []

    with path.open(newline="") as file:
        for row in csv.DictReader(file):
            sequence_ids.append(int(row["sequence_id"]))
            values.append(int(row["latency_ns"]))

    if len(values) != expected:
        raise RuntimeError("Incorrect chunk count")

    if sorted(sequence_ids) != list(range(expected)):
        raise RuntimeError("Missing or duplicate sequence IDs")

    if any(value <= 0 for value in values):
        raise RuntimeError("Invalid latency value")

    values.sort()

    return {
        "mean_latency_ms": statistics.mean(values) / 1e6,
        "p50_latency_ms": percentile(values, 50) / 1e6,
        "p95_latency_ms": percentile(values, 95) / 1e6,
        "p99_latency_ms": percentile(values, 99) / 1e6,
        "max_latency_ms": values[-1] / 1e6,
    }


def build_configurations(full):
    if full:
        return list(itertools.product(
            MODES,
            CAPACITIES,
            WORKERS,
            BLOCK_SIZES
        ))

    configurations = []

    for mode in MODES:
        configurations.extend([
            (mode, 2, 1, 4096),
            (mode, 16, 4, 65536),
            (mode, 512, 16, 1048576),
        ])

    return configurations


def main():
    parser = argparse.ArgumentParser()

    parser.add_argument(
        "--full",
        action="store_true",
        help="Run the complete experimental matrix"
    )

    args = parser.parse_args()

    configurations = build_configurations(args.full)
    trials = TRIALS if args.full else 1

    results_root = Path("results")
    results_root.mkdir(exist_ok=True)

    if shutil.disk_usage(results_root).free < 5 * 1024**3:
        raise RuntimeError("Insufficient free disk space")

    label = "full" if args.full else "pilot"

    results_dir = Path(tempfile.mkdtemp(
        prefix=f"parametric_{label}.",
        dir=results_root
    ))

    summary_path = results_dir / "summary.csv"

    total_runs = len(configurations) * trials
    completed = 0

    rng = random.Random(42)

    print(f"Configurations: {len(configurations)}")
    print(f"Trials: {trials}")
    print(f"Total executions: {total_runs}")
    print(f"Results directory: {results_dir}")

    with tempfile.TemporaryDirectory(
        dir=results_root
    ) as directory:

        lab = Path(directory)
        input_file = lab / "input.bin"
        output_file = lab / "output.bin"

        subprocess.run([
            "python3",
            "scripts/generate_data.py",
            "--size-mb", str(SIZE_MIB),
            "--output", str(input_file)
        ], check=True, timeout=120)

        input_bytes = input_file.stat().st_size
        input_mib = input_bytes / 1024**2

        with summary_path.open(
            "x", newline=""
        ) as summary_file:

            writer = None

            for trial in range(1, trials + 1):

                order = configurations.copy()
                rng.shuffle(order)

                for mode, k, w, b in order:

                    prefix = results_dir / (
                        f"{mode}_K{k}_W{w}_B{b}_T{trial}"
                    )

                    metrics = Path(f"{prefix}_metrics.csv")
                    latency = Path(f"{prefix}_latency.csv")
                    log_path = Path(f"{prefix}.log")

                    expected = (input_bytes + b - 1) // b

                    command = [
                        BIN, *MODES[mode],
                        "-i", str(input_file),
                        "-o", str(output_file),
                        "-w", str(w),
                        "-q", str(k),
                        "-b", str(b),
                        "-m", str(metrics),
                        "-l", str(latency)
                    ]

                    print(
                        f"\n[{completed + 1}/{total_runs}] "
                        f"{mode} K={k} W={w} B={b} "
                        f"Trial={trial}",
                        flush=True
                    )

                    with log_path.open("w") as log:

                        start = time.perf_counter_ns()

                        subprocess.run(
                            command,
                            check=True,
                            timeout=TIMEOUT,
                            stdout=log,
                            stderr=subprocess.STDOUT,
                            preexec_fn=set_limits
                        )

                        end = time.perf_counter_ns()

                        elapsed = (end - start) / 1e9
                        if elapsed <= 0:
                            raise RuntimeError("Elapsed time must be positive")

                        subprocess.run([
                            "python3",
                            "scripts/verify_checksum.py",
                            str(input_file),
                            str(output_file)
                        ],
                            check=True,
                            timeout=120,
                            stdout=log,
                            stderr=subprocess.STDOUT
                        )

                    with metrics.open() as file:
                        telemetry = next(csv.DictReader(file), None)
                    if telemetry is None:
                        raise RuntimeError(f"Empty metrics CSV: {metrics}")

                    latency_stats = analyze_latency(
                        latency, expected
                    )

                    row = {
                        "mode": mode,
                        "trial": trial,
                        "input_mib": input_mib,
                        "elapsed_s": elapsed,
                        "throughput_mib_s": input_mib / elapsed,
                        "chunks": expected,
                        **telemetry,
                        **latency_stats,
                        "voluntary_ctx_switches_per_s":
                            int(telemetry[
                                "voluntary_ctx_switches"
                            ]) / elapsed
                    }

                    if writer is None:
                        writer = csv.DictWriter(
                            summary_file,
                            fieldnames=row.keys()
                        )
                        writer.writeheader()

                    writer.writerow(row)
                    summary_file.flush()

                    completed += 1

                    print(
                        f"[PASS] "
                        f"{elapsed:.3f}s | "
                        f"{row['throughput_mib_s']:.2f} MiB/s | "
                        f"P99={row['p99_latency_ms']:.3f} ms",
                        flush=True
                    )

                    output_file.unlink()

    print(f"\nALL {completed}/{total_runs} RUNS PASSED")
    print(f"Results saved in: {results_dir}")


if __name__ == "__main__":
    main()
