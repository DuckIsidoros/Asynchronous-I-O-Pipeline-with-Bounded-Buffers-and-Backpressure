import argparse
import csv
from pathlib import Path

import matplotlib
matplotlib.use("Agg")

import matplotlib.pyplot as plt
import numpy as np

CAPACITIES = [2, 16, 64, 512]
WORKERS = [1, 2, 4, 8, 16]

BLOCK = 65536
FIXED_WORKERS = 4


def load_latency(path):
    with path.open() as file:
        return [
            int(row["latency_ns"]) / 1e6
            for row in csv.DictReader(file)
        ]


def plot_cdf(ax, values, label):
    values = np.sort(values)
    probability = np.arange(1, len(values) + 1) / len(values)

    ax.step(values, probability * 100, where="post", label=label)


def save(fig, plot_dir, name):
    fig.tight_layout()
    output = plot_dir / name
    fig.savefig(output, dpi=300)
    plt.close(fig)
    print(f"[PASS] Saved {output}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("parametric_dir", type=Path)
    parser.add_argument("bloat_dir", type=Path)
    args = parser.parse_args()

    plot_dir = args.parametric_dir / "plots"
    plot_dir.mkdir(exist_ok=True)

    with (args.parametric_dir / "statistics.csv").open() as file:
        rows = list(csv.DictReader(file))

    for mode in ("posix", "mmap"):

        # 1. Latency CDF
        fig, ax = plt.subplots(figsize=(9, 6))

        for k in CAPACITIES:
            values = []

            for trial in range(1, 4):
                path = args.parametric_dir / (
                    f"{mode}_K{k}_W4_B65536_T{trial}_latency.csv"
                )
                values.extend(load_latency(path))

            plot_cdf(ax, values, f"K={k}")

        ax.set_title(f"{mode.upper()} Latency CDF | W=4, B=64 KiB")
        ax.set_xlabel("Latency (ms)")
        ax.set_ylabel("Cumulative probability (%)")
        ax.set_xscale("log")
        ax.grid(True, alpha=0.3)
        ax.legend()

        save(fig, plot_dir, f"latency_cdf_{mode}.png")

        # 2. P99 vs worker count
        fig, ax = plt.subplots(figsize=(9, 6))

        for k in CAPACITIES:
            selected = [
                row for row in rows
                if row["mode"] == mode
                and int(row["queue_capacity"]) == k
                and int(row["chunk_size"]) == BLOCK
            ]

            selected.sort(key=lambda row: int(row["workers"]))

            ax.errorbar(
                [int(row["workers"]) for row in selected],
                [float(row["p99_latency_ms_mean"]) for row in selected],
                yerr=[
                    float(row["p99_latency_ms_std"])
                    for row in selected
                ],
                marker="o",
                capsize=4,
                label=f"K={k}"
            )

        ax.set_title(f"{mode.upper()} P99 Latency | B=64 KiB")
        ax.set_xlabel("Number of Workers")
        ax.set_ylabel("P99 Latency (ms)")
        ax.set_xscale("log", base=2)
        ax.set_xticks(WORKERS)
        ax.set_xticklabels(WORKERS)
        ax.grid(True, alpha=0.3)
        ax.legend()

        save(fig, plot_dir, f"p99_workers_{mode}.png")

        # 3. Throughput vs P99
        fig, ax = plt.subplots(figsize=(9, 6))

        for block, label in [
            (4096, "4 KiB"),
            (65536, "64 KiB"),
            (1048576, "1 MiB")
        ]:
            selected = [
                row for row in rows
                if row["mode"] == mode
                and int(row["chunk_size"]) == block
            ]

            ax.scatter(
                [float(row["p99_latency_ms_mean"]) for row in selected],
                [float(row["throughput_mib_s_mean"]) for row in selected],
                label=label,
                alpha=0.75
            )

        ax.set_title(f"{mode.upper()} Throughput vs P99")
        ax.set_xlabel("P99 Latency (ms)")
        ax.set_ylabel("Throughput (MiB/s)")
        ax.set_xscale("log")
        ax.grid(True, alpha=0.3)
        ax.legend(title="Block Size")

        save(fig, plot_dir, f"tradeoff_{mode}.png")

    # 4. Buffer bloat latency data
    bloat = {}

    for k in (2, 512):
        values = []

        for trial in range(1, 6):
            path = args.bloat_dir / f"K{k}_trial{trial}_latency.csv"
            values.extend(load_latency(path))

        bloat[k] = np.array(values)

    # 5. Buffer bloat CDF
    fig, ax = plt.subplots(figsize=(9, 6))

    for k, values in bloat.items():
        plot_cdf(ax, values, f"K={k}")

    ax.set_title("Buffer Bloat - Latency CDF")
    ax.set_xlabel("Latency (ms)")
    ax.set_ylabel("Cumulative probability (%)")
    ax.set_xscale("log")
    ax.grid(True, alpha=0.3)
    ax.legend()

    save(fig, plot_dir, "buffer_bloat_cdf.png")

    # 6. Buffer bloat histogram
    fig, ax = plt.subplots(figsize=(9, 6))

    minimum = min(v.min() for v in bloat.values())
    maximum = max(v.max() for v in bloat.values())

    bins = np.geomspace(minimum, maximum, 60)

    for k, values in bloat.items():
        ax.hist(
            values,
            bins=bins,
            weights=np.ones(len(values)) * 100 / len(values),
            histtype="step",
            linewidth=2,
            label=f"K={k}"
        )

    ax.set_title("Buffer Bloat - Latency Distribution")
    ax.set_xlabel("Latency (ms)")
    ax.set_ylabel("Samples per bin (%)")
    ax.set_xscale("log")
    ax.grid(True, alpha=0.3)
    ax.legend()

    save(fig, plot_dir, "buffer_bloat_histogram.png")

    print("ALL LATENCY PLOTS GENERATED")


if __name__ == "__main__":
    main()
