import csv
import subprocess
import tempfile
import time
from pathlib import Path

BIN = "./build/pipeline"
SIZE_MB = 100
TRIALS = 3

MODES = {
    "sequential": ["-S"],
    "posix": [],
    "mmap": ["-M"]
}

results = []

with tempfile.TemporaryDirectory() as directory:
    lab = Path(directory)
    input_file = lab / "input.bin"

    subprocess.run([
        "python3",
        "scripts/generate_data.py",
        "--size-mb", str(SIZE_MB),
        "--output", str(input_file)
    ], check=True)

    size_mib = input_file.stat().st_size / (1024 * 1024)

    for mode, flags in MODES.items():
        for trial in range(1, TRIALS + 1):

            output = lab / f"{mode}_{trial}.bin"
            metrics = lab / f"{mode}_{trial}.csv"

            command = [
                BIN, *flags,
                "-i", str(input_file),
                "-o", str(output),
                "-w", "4",
                "-q", "16",
                "-b", "65536",
                "-m", str(metrics)
            ]

            start = time.perf_counter_ns()

            subprocess.run(
                command,
                check=True,
                timeout=60
            )

            end = time.perf_counter_ns()

            elapsed = (end - start) / 1_000_000_000
            throughput = size_mib / elapsed

            subprocess.run([
                "python3",
                "scripts/verify_checksum.py",
                str(input_file),
                str(output)
            ], check=True, stdout=subprocess.DEVNULL)

            with metrics.open() as file:
                telemetry = next(csv.DictReader(file))

            results.append({
                "mode": mode,
                "trial": trial,
                "input_mib": size_mib,
                "elapsed_seconds": elapsed,
                "throughput_mib_s": throughput,
                **telemetry
            })

            print(
                f"[PASS] {mode} | Trial {trial} | "
                f"{elapsed:.4f}s | "
                f"{throughput:.2f} MiB/s"
            )

            output.unlink()

results_dir = Path("results")
results_dir.mkdir(exist_ok=True)

csv_path = results_dir / f"timing_{time.time_ns()}.csv"

with csv_path.open("x", newline="") as file:
    writer = csv.DictWriter(
        file,
        fieldnames=results[0].keys()
    )

    writer.writeheader()
    writer.writerows(results)

print(f"Results saved to: {csv_path}")
