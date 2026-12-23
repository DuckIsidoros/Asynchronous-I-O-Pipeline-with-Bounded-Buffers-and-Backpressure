import argparse
import csv
import itertools
import statistics
from collections import defaultdict
from pathlib import Path

METRICS = [
    "elapsed_s",
    "throughput_mib_s",
    "max_rss_kb",
    "mean_latency_ms",
    "p50_latency_ms",
    "p95_latency_ms",
    "p99_latency_ms",
    "max_latency_ms",
    "q1_max_occupancy",
    "q2_max_occupancy",
    "q1_producer_stall_ns",
    "q2_producer_stall_ns",
    "q1_consumer_stall_ns",
    "q2_consumer_stall_ns",
    "user_cpu_us",
    "system_cpu_us",
    "voluntary_ctx_switches_per_s"
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("result_dir", type=Path)
    args = parser.parse_args()

    with (args.result_dir / "summary.csv").open() as file:
        rows = list(csv.DictReader(file))

    if not rows:
        raise RuntimeError("summary.csv contains no data rows")

    if len(rows) != 360:
        raise RuntimeError(
            f"Expected 360 runs, found {len(rows)}"
        )

    groups = defaultdict(list)

    for row in rows:
        key = (
            row["mode"],
            int(row["queue_capacity"]),
            int(row["workers"]),
            int(row["chunk_size"])
        )

        groups[key].append(row)

    expected_configs = set(itertools.product(
        ["posix", "mmap"],
        [2, 16, 64, 512],
        [1, 2, 4, 8, 16],
        [4096, 65536, 1048576]
    ))

    if set(groups) != expected_configs:
        raise RuntimeError("Missing or unexpected configurations")

    aggregated = []

    for (mode, k, w, b), trials in sorted(groups.items()):

        trial_ids = sorted(int(row["trial"]) for row in trials)

        if trial_ids != [1, 2, 3]:
            raise RuntimeError(
                f"Invalid trials: {mode}, K={k}, W={w}, B={b}"
            )

        result = {
            "mode": mode,
            "queue_capacity": k,
            "workers": w,
            "chunk_size": b,
            "trials": len(trials)
        }

        for metric in METRICS:
            values = [
                float(row[metric])
                for row in trials
            ]

            result[f"{metric}_mean"] = statistics.mean(values)
            result[f"{metric}_std"] = statistics.stdev(values)

        aggregated.append(result)

    output = args.result_dir / "statistics.csv"

    with output.open("w", newline="") as file:
        writer = csv.DictWriter(
            file,
            fieldnames=aggregated[0].keys()
        )

        writer.writeheader()
        writer.writerows(aggregated)

    print("PASS: All configurations and trials validated")
    print(f"Total executions: {len(rows)}")
    print(f"Configurations: {len(groups)}")
    print(f"Aggregated rows: {len(aggregated)}")
    print(f"Results saved to: {output}")


if __name__ == "__main__":
    main()
