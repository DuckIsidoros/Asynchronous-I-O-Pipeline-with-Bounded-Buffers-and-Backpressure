import argparse
import csv
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt

WORKERS = [1, 2, 4, 8, 16]
CAPACITIES = [2, 16, 64, 512]

BLOCK_SIZES = {
    4096: "4 KiB",
    65536: "64 KiB",
    1048576: "1 MiB"
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("result_dir", type=Path)
    args = parser.parse_args()

    with (args.result_dir / "statistics.csv").open() as file:
        rows = list(csv.DictReader(file))

    plot_dir = args.result_dir / "plots"
    plot_dir.mkdir(exist_ok=True)

    for mode in ("posix", "mmap"):
        for block, label in BLOCK_SIZES.items():

            fig, ax = plt.subplots(figsize=(9, 6))

            for k in CAPACITIES:

                selected = [
                    row for row in rows
                    if row["mode"] == mode
                    and int(row["chunk_size"]) == block
                    and int(row["queue_capacity"]) == k
                ]

                selected.sort(
                    key=lambda row: int(row["workers"])
                )

                workers = [
                    int(row["workers"])
                    for row in selected
                ]

                if workers != WORKERS:
                    raise RuntimeError(
                        "Incomplete configuration"
                    )

                means = [
                    float(row["throughput_mib_s_mean"])
                    for row in selected
                ]

                errors = [
                    float(row["throughput_mib_s_std"])
                    for row in selected
                ]

                ax.errorbar(
                    workers,
                    means,
                    yerr=errors,
                    marker="o",
                    capsize=4,
                    linewidth=1.8,
                    label=f"K = {k}"
                )

            ax.set_title(
                f"{mode.upper()} Throughput Saturation"
                f" - Block Size {label}"
            )

            ax.set_xlabel("Number of Workers (W)")
            ax.set_ylabel("Throughput (MiB/s)")

            ax.set_xscale("log", base=2)
            ax.set_xticks(WORKERS)
            ax.set_xticklabels(WORKERS)
            ax.set_ylim(bottom=0)

            ax.grid(True, alpha=0.3)
            ax.legend(title="Queue Capacity")

            fig.tight_layout()

            output = plot_dir / (
                f"saturation_{mode}_B{block}.png"
            )

            fig.savefig(output, dpi=300)
            plt.close(fig)

            print(f"[PASS] Saved {output}")

    print("ALL SATURATION PLOTS GENERATED")


if __name__ == "__main__":
    main()
