# Architecture Overview

This project is a C11 POSIX multi-threaded I/O pipeline (`AsynchronousIOPipeline`, producing the `pipeline` binary) built around a **Reader → Bounded Queue (`q1`) → Worker Pool → Bounded Queue (`q2`) → Writer** architecture. It enforces bounded memory usage, backpressure, strict sequential output ordering, single-ownership buffer transfer, and per-run telemetry export.

---

## High-Level Data Flow

```mermaid
flowchart LR
    In["Input FD / stdin"] --> R["reader_thread (src/reader.c)"]
    R -->|"push chunk_t* (q1)"| Q1["bounded_queue_t q1"]
    Q1 -->|"pop chunk_t*"| W1["worker_thread[0..W-1] (src/worker.c)"]
    W1 -->|"push chunk_t* (q2)"| Q2["bounded_queue_t q2"]
    Q2 -->|"pop chunk_t*"| Wr["writer_thread (src/writer.c)"]
    Wr -->|"in-order commit"| Out["Output FD / stdout"]
    Q1 -.->|"stall_ns, max_occupancy"| Tel["telemetry (src/telemetry.c)"]
    Q2 -.->|"stall_ns, max_occupancy"| Tel
    Tel -.->|"CSV (-m)"| CSV["Telemetry CSV"]
```

1. **Orchestration ([src/main.c](src/main.c))**: Parses CLI flags (`-i`, `-o`, `-w`, `-q`, `-b`, `-m`, `-h`), opens file descriptors (defaulting to `STDIN_FILENO` / `STDOUT_FILENO`), initializes two bounded queues (`q1`, `q2`), spawns `1` reader thread, `W` worker threads, and `1` writer thread, joins all threads, collects/exports telemetry, and drains/destroys queues.
2. **Ingestion ([src/reader.c](src/reader.c))**: Reads fixed-size `chunk_t` buffers from `fd_in` with short-read and `EINTR` retry handling, assigns monotonically increasing `seq_id`s, pushes chunks into `q1`, and emits `num_workers` EOF sentinel chunks (`is_eof == true`) upon EOF.
3. **Processing ([src/worker.c](src/worker.c))**: Each worker pops chunks from `q1`, forwards EOF sentinels to `q2` and exits, or applies `ctx->transform(chunk)` (defaulting to `default_transform` validation) before pushing to `q2`.
4. **Ordered Egress ([src/writer.c](src/writer.c))**: Pops chunks from `q2`, buffers out-of-order chunks in a `seq_id`-sorted linked list (`pending_entry_t`), drains contiguous sequences to `fd_out` with short-write and `EINTR` retry handling, and exits once all `num_workers` EOF sentinels are received and `pending_head == NULL`.

---

## Module Breakdown

| Module | Files | Responsibility |
| :--- | :--- | :--- |
| **Chunk & Ownership** | [include/common.h](include/common.h), [src/common.c](src/common.c) | Defines `chunk_t` (`data`, `capacity`, `size`, `seq_id`, `is_eof`), lifecycle helpers (`chunk_create`, `chunk_create_sentinel`, `chunk_destroy`), and invariant checks (`assert_chunk_valid`, `assert_single_ownership`). |
| **Bounded Circular Queue** | [include/bounded_queue.h](include/bounded_queue.h), [src/bounded_queue.c](src/bounded_queue.c) | Thread-safe ring buffer (`bounded_queue_t`) using `pthread_mutex_t` and `not_full` / `not_empty` condition variables. Tracks `max_occupancy`, `producer_stall_ns`, and `consumer_stall_ns`. |
| **Reader** | [include/reader.h](include/reader.h), [src/reader.c](src/reader.c) | `reader_thread` ingestion loop with `EINTR`/short-read handling and EOF sentinel fan-out. |
| **Worker Pool** | [include/worker.h](include/worker.h), [src/worker.c](src/worker.c) | `worker_thread` (and `worker_routine` alias) executing `in_queue → transform → out_queue` and failure-isolation cleanup. |
| **Writer** | [include/writer.h](include/writer.h), [src/writer.c](src/writer.c) | `writer_thread` sequence-ordered commit engine (`insert_pending_chunk`, `drain_contiguous_pending`, `write_chunk_payload`). |
| **Telemetry** | [include/telemetry.h](include/telemetry.h), [src/telemetry.c](src/telemetry.c) | `telemetry_collect_process` (`getrusage` RSS + `/proc/self/io` counters) and `telemetry_export_csv`. |
| **Entrypoint** | [src/main.c](src/main.c) | CLI parsing, thread/queue lifecycle management, telemetry reporting, and teardown. |

---

## Core Invariants & Failure Handling

- **Bounded Capacity (`assert_inv1`)**: Enforced in [src/bounded_queue.c](src/bounded_queue.c) (`q->count <= q->capacity`) before and after every push/pop.
- **Chunk Validity (`assert_chunk_valid`)**: Enforced in [include/common.h](include/common.h) — EOF sentinels must have `data == NULL` and `size == 0`; regular chunks must have `capacity > 0`, `data != NULL`, and `size <= capacity`.
- **Single Ownership (`assert_single_ownership`)**: `bounded_queue_push` and `chunk_destroy` take double pointers (`pipeline_block_t **` / `chunk_t **`) and null out the caller's pointer upon transfer or destruction.
- **Stage Failure Isolation & Reclamation**:
  - If `bounded_queue_push` fails in `worker_thread` (`cleanup` label in [src/worker.c](src/worker.c)), the worker calls `bounded_queue_shutdown` on both `in_queue` and `out_queue` (broadcasting `not_full` and `not_empty` to wake blocked threads) and frees its in-flight chunk via `chunk_destroy`.
  - On shutdown, `drain_and_destroy_queue` in [src/main.c](src/main.c) and `bounded_queue_destroy` in [src/bounded_queue.c](src/bounded_queue.c) free any remaining queued blocks.

---

## Telemetry & Instrumentation

- **Queue Telemetry (`queue_telemetry_t`)**: Captured via `bounded_queue_get_telemetry` in [src/bounded_queue.c](src/bounded_queue.c), measuring:
  - `current_occupancy`, `max_occupancy`, `capacity`
  - `producer_stall_ns` and `consumer_stall_ns` using `clock_gettime(CLOCK_MONOTONIC, ...)` around `pthread_cond_wait`.
- **Process Telemetry (`process_telemetry_t`)**: Captured via `telemetry_collect_process` in [src/telemetry.c](src/telemetry.c), reading:
  - Peak RSS (`ru_maxrss` in KiB) via `getrusage(RUSAGE_SELF, ...)`
  - Linux I/O counters (`rchar`, `wchar`, `read_bytes`, `write_bytes`) from `/proc/self/io`.
- **CSV Export**: When `-m <csv_path>` is passed to `pipeline`, `telemetry_export_csv` appends a row (writing the header if the file is empty) containing `workers`, `queue_capacity`, `chunk_size`, queue occupancy/stall metrics, and process I/O/RSS metrics.

---

## Build, Testing & Scripts

- **Build**: Both [CMakeLists.txt](CMakeLists.txt) and [Makefile](Makefile) compile `src/*.c` with C11 (`-std=c11 -Wall -Wextra -Werror -pedantic -pthread`) into `build/pipeline` (also wrapped by [build.sh](build.sh)).
- **Tests**: [run_tests.sh](run_tests.sh) runs end-to-end SHA-256 integrity checks across empty, small, chunk-aligned, multi-chunk, backpressure (`Q=2`), 10 MB stress, and `stdin`/`stdout` redirection scenarios, alongside utility tests.
- **Utility Scripts**:
  - [scripts/generate_data.py](scripts/generate_data.py): Synthetic test data generator with `.sha256` sidecar output.
  - [scripts/verify_checksum.py](scripts/verify_checksum.py): SHA-256 verification helper.
  - [scripts/plot_benchmarks.py](scripts/plot_benchmarks.py): Benchmark plotting script.
