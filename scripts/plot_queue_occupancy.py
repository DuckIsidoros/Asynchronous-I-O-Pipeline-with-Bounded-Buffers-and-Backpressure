import csv
import subprocess
import tempfile
from pathlib import Path

import matplotlib
matplotlib.use("Agg")

import matplotlib.pyplot as plt

MODES = {
    "posix": [],
    "mmap": ["-M"]
}

CAPACITIES = [2, 512]

root = Path("results")
root.mkdir(exist_ok=True)

result_dir = Path(tempfile.mkdtemp(
    prefix="queue_occupancy.",
    dir=root
))

with tempfile.TemporaryDirectory() as directory:

    lab = Path(directory)
    input_file = lab / "input.bin"
    output_file = lab / "output.bin"

    subprocess.run([
        "python3", "scripts/generate_data.py",
        "--size-mb", "100",
        "--output", str(input_file)
    ], check=True, timeout=120)

    for mode, flags in MODES.items():

        fig, axes = plt.subplots(
            2, 1,
            figsize=(10, 7),
            sharex=True,
            sharey=True
        )

        for ax, k in zip(axes, CAPACITIES):

            trace = result_dir / f"{mode}_K{k}_trace.csv"
            metrics = result_dir / f"{mode}_K{k}_metrics.csv"

            print(f"=== {mode.upper()} | K={k} ===")

            subprocess.run([
                "./build/pipeline", *flags,
                "-i", str(input_file),
                "-o", str(output_file),
                "-w", "4",
                "-q", str(k),
                "-b", "65536",
                "-d", "1000",
                "-t", str(trace),
                "-m", str(metrics)
            ], check=True, timeout=60)

            subprocess.run([
                "python3",
                "scripts/verify_checksum.py",
                str(input_file),
                str(output_file)
            ], check=True, timeout=120)

            with trace.open(newline="") as file:
                rows = list(csv.DictReader(file))

            times = [
                int(r["elapsed_ns"]) / 1e9
                for r in rows
            ]

            q1 = [
                int(r["q1_occupancy"])
                for r in rows
            ]

            q2 = [
                int(r["q2_occupancy"])
                for r in rows
            ]

            if any(not 0 <= n <= k for n in q1 + q2):
                raise RuntimeError("Invalid queue occupancy")

            ax.plot(
                times,
                [n / k * 100 for n in q1],
                label="Queue 1",
                linewidth=1.5
            )

            ax.plot(
                times,
                [n / k * 100 for n in q2],
                label="Queue 2",
                linestyle="--",
                linewidth=1.5
            )

            ax.set_title(f"Queue Capacity K = {k}")
            ax.set_ylabel("Occupancy (%)")
            ax.set_ylim(-5, 105)
            ax.grid(True, alpha=0.3)
            ax.legend(loc="lower right")

            print(f"Samples: {len(rows)}")
            print(f"Q1 max: {max(q1)}/{k}")
            print(f"Q2 max: {max(q2)}/{k}")
            print("[PASS] Queue occupancy recorded")

            output_file.unlink()

        axes[-1].set_xlabel("Elapsed Time (seconds)")

        fig.suptitle(
            f"{mode.upper()} Queue Occupancy Over Time"
        )

        fig.tight_layout()

        chart = result_dir / f"occupancy_{mode}.png"

        fig.savefig(chart, dpi=300)
        plt.close(fig)

        print(f"[PASS] Saved {chart}")

print("\nALL QUEUE OCCUPANCY EXPERIMENTS PASSED")
print(f"Results saved in: {result_dir}")
