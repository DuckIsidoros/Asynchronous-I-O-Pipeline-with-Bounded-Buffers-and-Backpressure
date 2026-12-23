import argparse
import csv
import math
import statistics


def percentile(values, p):
    values = sorted(values)
    index = math.ceil(p / 100 * len(values)) - 1
    return values[index]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("csv_file")
    parser.add_argument("--expected", type=int, required=True)
    args = parser.parse_args()

    sequence_ids = []
    latencies = []

    with open(args.csv_file, newline="") as file:
        reader = csv.DictReader(file)

        for row in reader:
            sequence_ids.append(int(row["sequence_id"]))
            latencies.append(int(row["latency_ns"]))

    if len(latencies) != args.expected:
        raise SystemExit("FAIL: Incorrect chunk count")

    if sorted(sequence_ids) != list(range(args.expected)):
        raise SystemExit("FAIL: Missing or duplicate sequence IDs")

    if any(value <= 0 for value in latencies):
        raise SystemExit("FAIL: Invalid latency value")

    print("PASS: Latency validation successful")
    print(f"Chunks: {len(latencies)}")

    if not latencies:
        print("No data chunks to analyze")
        return

    print(f"Min:  {min(latencies) / 1000:.3f} us")
    print(f"Mean: {statistics.mean(latencies) / 1000:.3f} us")
    print(f"P50:  {percentile(latencies, 50) / 1000:.3f} us")
    print(f"P95:  {percentile(latencies, 95) / 1000:.3f} us")
    print(f"P99:  {percentile(latencies, 99) / 1000:.3f} us")
    print(f"Max:  {max(latencies) / 1000:.3f} us")


if __name__ == "__main__":
    main()
