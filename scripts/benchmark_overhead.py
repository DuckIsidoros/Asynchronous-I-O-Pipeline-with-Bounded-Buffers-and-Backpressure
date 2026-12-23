import csv
import random
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

SIZE_MIB = 100
BLOCK_SIZE = 4096
TRIALS = 3

MODES = {
    "sequential": ["-S"],
    "posix": [],
    "mmap": ["-M"]
}

root = Path("results")
root.mkdir(exist_ok=True)

result_dir = Path(tempfile.mkdtemp(
    prefix="measurement_overhead.",
    dir=root
))

rows = []
rng = random.Random(42)

with tempfile.TemporaryDirectory() as directory:

    lab = Path(directory)
    input_file = lab / "input.bin"
    output_file = lab / "output.bin"

    subprocess.run([
        "python3", "scripts/generate_data.py",
        "--size-mb", str(SIZE_MIB),
        "--output", str(input_file)
    ], check=True, timeout=120)

    expected = (
        input_file.stat().st_size + BLOCK_SIZE - 1
    ) // BLOCK_SIZE

    for trial in range(1, TRIALS + 1):

        modes = list(MODES)
        rng.shuffle(modes)

        for mode in modes:

            conditions = [False, True]
            rng.shuffle(conditions)

            for enabled in conditions:

                state = "ON" if enabled else "OFF"

                prefix = result_dir / (
                    f"{mode}_T{trial}_{state}"
                )

                metrics = Path(f"{prefix}_metrics.csv")
                latency = Path(f"{prefix}_latency.csv")

                command = [
                    "./build/pipeline",
                    *MODES[mode],
                    "-i", str(input_file),
                    "-o", str(output_file),
                    "-w", "4",
                    "-q", "16",
                    "-b", str(BLOCK_SIZE),
                    "-m", str(metrics)
                ]

                if enabled:
                    command.extend(["-l", str(latency)])

                with open(f"{prefix}.log", "w") as log:

                    start = time.perf_counter_ns()

                    subprocess.run(
                        command,
                        check=True,
                        timeout=60,
                        stdout=log,
                        stderr=subprocess.STDOUT
                    )

                    elapsed = (
                        time.perf_counter_ns() - start
                    ) / 1e9

                    subprocess.run([
                        "python3",
                        "scripts/verify_checksum.py",
                        str(input_file),
                        str(output_file)
                    ], check=True, timeout=120, stdout=log)

                    if enabled:
                        subprocess.run([
                            "python3",
                            "scripts/analyze_latency.py",
                            str(latency),
                            "--expected", str(expected)
                        ], check=True, stdout=log)

                rows.append({
                    "mode": mode,
                    "trial": trial,
                    "latency_logging": state,
                    "elapsed_s": elapsed,
                    "throughput_mib_s": SIZE_MIB / elapsed
                })

                with (result_dir / "summary.csv").open(
                    "w", newline=""
                ) as file:

                    writer = csv.DictWriter(
                        file, fieldnames=rows[0].keys()
                    )

                    writer.writeheader()
                    writer.writerows(rows)

                print(
                    f"[{len(rows)}/18] PASS | "
                    f"{mode} | Trial {trial} | "
                    f"Logging {state} | "
                    f"{elapsed:.3f}s",
                    flush=True
                )

                output_file.unlink()

print("\n=== Measurement Overhead Results ===")

aggregated = []

for mode in MODES:

    off = [
        r["elapsed_s"] for r in rows
        if r["mode"] == mode
        and r["latency_logging"] == "OFF"
    ]

    on = [
        r["elapsed_s"] for r in rows
        if r["mode"] == mode
        and r["latency_logging"] == "ON"
    ]

    mean_off = statistics.mean(off)
    mean_on = statistics.mean(on)

    overhead = (
        (mean_on - mean_off) / mean_off
    ) * 100

    aggregated.append({
        "mode": mode,
        "mean_off_s": mean_off,
        "std_off_s": statistics.stdev(off),
        "mean_on_s": mean_on,
        "std_on_s": statistics.stdev(on),
        "overhead_percent": overhead
    })

    print(f"\n{mode.upper()}")
    print(f"Logging OFF: {mean_off:.4f}s")
    print(f"Logging ON:  {mean_on:.4f}s")
    print(f"Overhead:    {overhead:.2f}%")

with (result_dir / "statistics.csv").open(
    "w", newline=""
) as file:

    writer = csv.DictWriter(
        file, fieldnames=aggregated[0].keys()
    )

    writer.writeheader()
    writer.writerows(aggregated)

print("\nALL 18 MEASUREMENT OVERHEAD RUNS PASSED")
print(f"Results saved in: {result_dir}")
