import csv
import random
import statistics
import subprocess
import tempfile
import time
from pathlib import Path


MODES = {
    "posix": [],
    "mmap": ["-M"]
}

DELAYS = [0, 1000]
TRIALS = 3

PSI_PATH = Path("/proc/pressure/io")


def read_psi():
    values = {}

    for line in PSI_PATH.read_text().splitlines():
        fields = line.split()

        for field in fields[1:]:
            if field.startswith("total="):
                values[fields[0]] = int(field.split("=")[1])

    return values


if not PSI_PATH.is_file():
    raise SystemExit("Linux I/O PSI is unavailable")

root = Path("results")
root.mkdir(exist_ok=True)

result_dir = Path(tempfile.mkdtemp(
    prefix="io_wait.",
    dir=root
))

rows = []
rng = random.Random(42)

with tempfile.TemporaryDirectory(dir=root) as directory:

    lab = Path(directory)
    input_file = lab / "input.bin"
    output_file = lab / "output.bin"

    subprocess.run([
        "python3", "scripts/generate_data.py",
        "--size-mb", "100",
        "--output", str(input_file)
    ], check=True, timeout=120)

    for trial in range(1, TRIALS + 1):

        configs = [
            (mode, delay)
            for mode in MODES
            for delay in DELAYS
        ]

        rng.shuffle(configs)

        for mode, delay in configs:

            prefix = result_dir / (
                f"{mode}_D{delay}_T{trial}"
            )

            metrics = Path(f"{prefix}_metrics.csv")

            command = [
                "./build/pipeline", *MODES[mode],
                "-i", str(input_file),
                "-o", str(output_file),
                "-w", "4",
                "-q", "16",
                "-b", "65536",
                "-d", str(delay),
                "-m", str(metrics)
            ]

            with open(f"{prefix}.log", "w") as log:

                before = read_psi()
                start = time.perf_counter()

                subprocess.run(
                    command,
                    check=True,
                    timeout=60,
                    stdout=log,
                    stderr=subprocess.STDOUT
                )

                elapsed = time.perf_counter() - start
                after = read_psi()

                subprocess.run([
                    "python3",
                    "scripts/verify_checksum.py",
                    str(input_file),
                    str(output_file)
                ], check=True, timeout=120, stdout=log)

            with metrics.open() as file:
                telemetry = next(csv.DictReader(file))

            some_us = after["some"] - before["some"]
            full_us = after["full"] - before["full"]

            rows.append({
                "mode": mode,
                "trial": trial,
                "delay_us": delay,
                "elapsed_s": elapsed,
                "psi_some_us": some_us,
                "psi_full_us": full_us,
                **telemetry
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
                f"[{len(rows)}/12] PASS | "
                f"{mode} | Delay={delay} | "
                f"PSI some={some_us} us | "
                f"PSI full={full_us} us"
            )

            output_file.unlink()

print("\n=== I/O Pressure Summary ===")

for mode in MODES:
    for delay in DELAYS:

        selected = [
            r for r in rows
            if r["mode"] == mode
            and r["delay_us"] == delay
        ]

        some = statistics.mean(
            r["psi_some_us"] for r in selected
        )

        full = statistics.mean(
            r["psi_full_us"] for r in selected
        )

        print(
            f"{mode} | Delay={delay} | "
            f"Mean PSI some={some:.2f} us | "
            f"Mean PSI full={full:.2f} us"
        )

print("\nALL 12 I/O WAIT RUNS PASSED")
print(f"Results saved in: {result_dir}")
