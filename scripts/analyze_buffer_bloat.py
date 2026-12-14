import argparse
import csv
import math
import statistics
from pathlib import Path


def percentile(values, p):
    values = sorted(values)
    return values[math.ceil(p / 100 * len(values)) - 1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("result_dir", type=Path)
    args = parser.parse_args()

    rows = []

    for k in (2, 512):
        for trial in range(1, 6):

            prefix = args.result_dir / f"K{k}_trial{trial}"

            with open(f"{prefix}_metrics.csv") as file:
                metrics = next(csv.DictReader(file))

            with open(f"{prefix}_latency.csv") as file:
                latencies = [
                    int(row["latency_ns"])
                    for row in csv.DictReader(file)
                ]

            elapsed = float(
                Path(f"{prefix}_time.txt").read_text().strip()
            )

            rows.append({
                "queue_capacity": k,
                "trial": trial,
                "elapsed_s": elapsed,
                "throughput_mib_s": 100 / elapsed,
                "peak_rss_mib": int(metrics["max_rss_kb"]) / 1024,
                "mean_latency_ms": statistics.mean(latencies) / 1e6,
                "p50_latency_ms": percentile(latencies, 50) / 1e6,
                "p95_latency_ms": percentile(latencies, 95) / 1e6,
                "p99_latency_ms": percentile(latencies, 99) / 1e6,
                "max_latency_ms": max(latencies) / 1e6,
                "q1_max_occupancy": int(metrics["q1_max_occupancy"]),
                "q2_max_occupancy": int(metrics["q2_max_occupancy"]),
                "q1_producer_stall_s":
                    int(metrics["q1_producer_stall_ns"]) / 1e9,
                "q2_producer_stall_s":
                    int(metrics["q2_producer_stall_ns"]) / 1e9,
            })

    output = args.result_dir / "summary.csv"

    with output.open("w", newline="") as file:
        writer = csv.DictWriter(file, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)

    summary_rows = []

    for metric in list(rows[0].keys())[2:]:

        print(f"\n{metric}")

        for k in (2, 512):
            values = [
                row[metric]
                for row in rows
                if row["queue_capacity"] == k
            ]

            mean = statistics.mean(values)
            std = statistics.stdev(values)

            summary_rows.append({
                "queue_capacity": k,
                "metric": metric,
                "trials": len(values),
                "mean": mean,
                "std": std,
            })

            print(f"K={k}: {mean:.3f} +/- {std:.3f}")

    output = args.result_dir / "statistics.csv"

    with output.open("w", newline="") as file:
        writer = csv.DictWriter(
            file, fieldnames=summary_rows[0].keys()
        )
        writer.writeheader()
        writer.writerows(summary_rows)

    print("\nPASS: Statistical analysis completed")
    print(f"Results saved in: {args.result_dir}")


if __name__ == "__main__":
    main()
