# System Specification & Invariants

Phase 4 specification for **Project 11: Asynchronous I/O Pipeline with Bounded Buffers and Backpressure**, verified directly against `source_code/` (`include/` and `src/`).

---

## 1. Buffer Single-Ownership Lifecycle

Every data block (`chunk_t`) and EOF sentinel has **strictly one owner** at any instant. Ownership transfers only by double-pointer handoff (`&chunk`), which sets the caller's pointer to `NULL` immediately after transfer or destruction so no dangling alias can be dereferenced or double-freed.

```mermaid
flowchart LR
    R["Reader\n(chunk_create / sentinel)"] -->|"bounded_queue_push(&chunk)\n(*chunk_ref = NULL)"| Q1["Queue q1\n(slot owner)"]
    Q1 -->|"bounded_queue_pop(&chunk)\n(slot = NULL)"| W["Worker Thread\n(transform / forward)"]
    W -->|"bounded_queue_push(&chunk)\n(*chunk_ref = NULL)"| Q2["Queue q2\n(slot owner)"]
    Q2 -->|"bounded_queue_pop(&chunk)\n(slot = NULL)"| WR["Writer Thread\n(in-order commit / pending list)"]
    WR -->|"chunk_destroy(&chunk)\n(*chunk_ref = NULL)"| F["Freed"]
    R -. "push rejected / read_failed / empty EOF" .-> F
    W -. "push rejected / cleanup" .-> F
    Q1 -. "drain_and_destroy_queue / bounded_queue_destroy" .-> F
    Q2 -. "drain_and_destroy_queue / bounded_queue_destroy" .-> F
```

| Stage | Current Owner | Handoff / Release Mechanism |
| --- | --- | --- |
| Allocation | Reader (`reader_thread` / `mmap_reader_thread`) | `chunk_create()` or `chunk_create_sentinel()` (`src/common.c:6`, `L42`). Unused/rejected chunks are freed immediately via `chunk_destroy(&chunk)`. |
| Stage 1 buffer | `q1.slots[tail]` | `bounded_queue_push()` stores `*block_ref` and sets `*block_ref = NULL` (`src/bounded_queue.c:49`). |
| Processing | Single Worker thread | `bounded_queue_pop()` transfers `q1.slots[head]` to local `chunk` and clears the slot to `NULL` (`src/bounded_queue.c:88`). |
| Stage 2 buffer | `q2.slots[tail]` | `bounded_queue_push()` stores `*block_ref` and sets `*block_ref = NULL`. |
| Reordering / Egress | Writer thread (or `pending_entry_t` list) | `writer_thread` commits in `seq_id` order (`src/writer.c:221`), buffers out-of-order chunks in `pending_head` (`src/writer.c:109`), drains contiguous entries (`src/writer.c:138`), and frees via `chunk_destroy(&chunk)`. |
| Teardown | Main / `drain_and_destroy_queue` | Drains residual slots via `bounded_queue_pop()` + `chunk_destroy()`, then frees queue array (`src/main.c:75`, `src/bounded_queue.c:139`). |

> **Layout safety:** `pipeline_block_t.data` is aligned at offset 0 (`include/bounded_queue.h:9-15`) to match `chunk_t.data` (`include/common.h:9-18`), and `q->slots` is allocated with `calloc` (`src/bounded_queue.c:28`). Thus even if `bounded_queue_destroy()` is called on a non-empty queue, freeing `q->slots[i]->data` safely frees the payload buffer (or skips `NULL` for EOF sentinels) without corrupting memory.

---

## 2. Pipeline State-Transition Diagram

```mermaid
stateDiagram-v2
    [*] --> Initializing
    Initializing --> Running: queues + threads created
    Initializing --> Cleanup: init/alloc failed

    state Running {
        [*] --> Reading
        Reading --> BackpressureStallQ1: q1.count == q1.capacity
        BackpressureStallQ1 --> Reading: consumer pops (not_full)
        Reading --> Processing: q1 pop succeeds
        Processing --> BackpressureStallQ2: q2.count == q2.capacity
        BackpressureStallQ2 --> Processing: writer pops (not_full)
        Processing --> Writing: q2 pop succeeds
        Writing --> Writing: out-of-order buffered in pending_head
        Writing --> Reading: chunk committed & destroyed
    }

    Running --> EofDraining: EOF on input (num_workers sentinels pushed)
    EofDraining --> Cleanup: sentinels_received == num_workers && pending_head == NULL

    Running --> Failover: SIGUSR1 on worker 0 (W > 1)
    Failover --> Running: extra sentinel(UINT64_MAX) pushed; peer workers finish

    Running --> Aborting: read_failed / write_failed / SIGUSR1 (W == 1)
    Aborting --> Cleanup: bounded_queue_shutdown(q1/q2), pending list cleared, exit 1

    Cleanup --> [*]: pthread_join all, telemetry exported, queues drained & destroyed
```

---

## 3. Invariant-to-Code Mapping (`Inv1`–`Inv4`)

| Invariant | Statement | Enforcement & Code Locations |
| --- | --- | --- |
| **$\mathbf{Inv}1$** (Bounded capacity) | At all times under `q->lock`, $0 \le \text{count} \le \text{capacity}$; memory stays bounded by $K$. | `assert_inv1(q)` checks `q->count <= q->capacity` (`src/bounded_queue.c:6`). Checked in `bounded_queue_init` (`L45`), before/after enqueue (`L71`, `L81`), and before/after dequeue (`L111`, `L120`). Producers wait in `while (q->count == q->capacity && !q->is_shutdown)` (`L56-L60`). |
| **$\mathbf{Inv}2$** (Strict ordering & no loss/duplication) | Accepted data chunks carry strictly monotonic `seq_id` ($0, 1, 2, \dots$) and are committed to egress in exact order without loss or duplication. | Reader assigns monotonic `seq_id++` only when `bytes_read > 0 && !ctx->read_failed` (`src/reader.c:76-82`). Writer commits strictly when `chunk->seq_id == expected_seq_id` (`src/writer.c:221`), otherwise inserts sorted into `pending_head` (`src/writer.c:109`) and drains contiguous successors (`src/writer.c:138`). In `mmap` mode, each chunk writes to deterministic offset `seq_id * chunk_size` (`src/mmap_pipeline.c:117`). |
| **$\mathbf{Inv}3$** (Synchronization & backpressure liveness) | All shared ring-buffer state (`slots`, `head`, `tail`, `count`, `is_shutdown`, stall counters) is accessed only while holding `q->lock`, with condvar signaling on transitions and broadcast on shutdown. | `pthread_mutex_lock`/`unlock` guards `bounded_queue_push` (`src/bounded_queue.c:49`), `bounded_queue_pop` (`L88`), `bounded_queue_shutdown` (`L127`), and `bounded_queue_get_telemetry`. Consumers wait on `not_empty` (`L95-L99`); producers wait on `not_full` (`L56-L60`). Push signals `not_empty` (`L83`); pop signals `not_full` (`L122`). Shutdown sets `is_shutdown = true` (`L133`) and calls `pthread_cond_broadcast` on both condvars (`L134-L135`). |
| **$\mathbf{Inv}4$** (Single ownership & clean sentinels) | Every chunk has at most one live pointer owner; EOF sentinels hold `data == NULL` and `size == 0`; callers null their pointer upon handoff or destruction. | `assert_chunk_valid(chunk)` enforces sentinel and regular payload bounds (`include/common.h:20`; called in `src/common.c:37, 59, 74`). `assert_single_ownership(chunk_ref)` asserts `*chunk_ref == NULL` (`include/common.h:37`; called in `src/common.c:88`, `src/reader.c:92, 129`, `src/worker.c`, `src/writer.c`, `src/mmap_pipeline.c`). `bounded_queue_push` nulls `*block_ref = NULL` under lock (`src/bounded_queue.c:80`). |

---

## 4. Failure Recovery Analysis

| Failure / Fault Scenario | Detection & Handling | Buffer Reclamation & Exit Behavior |
| --- | --- | --- |
| **Short read / short write (partial I/O)** | `read()` / `write()` loops advance `bytes_read` / `bytes_written` until `chunk_size` (or EOF) / `chunk->size` is reached (`src/reader.c:40-55`, `src/writer.c:69-77`, `src/sequential.c`). | No chunk is dropped or duplicated; mock short writes (`-E`, `mock_write_wrapper`, `src/writer.c:34`) slice writes to 64 bytes and pass SHA-256 verification. |
| **Interrupted syscall (`EINTR`)** | `errno == EINTR` triggers immediate retry in `reader_thread` (`src/reader.c:59`), `write_chunk_payload` (`src/writer.c:79`), `nanosleep` backoff loops (`src/reader.c:13`, `src/writer.c:28`), and `sequential.c`. | Transparent to downstream stages; zero data loss. |
| **Temporary unavailability (`EAGAIN` / `EWOULDBLOCK`)** | Detected in `reader_thread` (`src/reader.c:63`), `write_chunk_payload` (`src/writer.c:83`), and `sequential.c`. Retries after 100 µs `nanosleep` backoff to avoid busy-spin. | Transparent retry without prematurely aborting non-blocking fds/pipes. |
| **Fatal read error (e.g., `EIO`, `EBADF`)** | Sets `ctx->read_failed = 1`, skips pushing the partial chunk, discards it via `chunk_destroy(&chunk)`, and calls `bounded_queue_shutdown(ctx->out_queue)` (`src/reader.c:69, 76, 107-109`). | Downstream drains any prior accepted chunks and exits without hanging. `main()` detects `r_ctx.read_failed` (`src/main.c:543`), prints `"Pipeline read failed"`, and exits `1`. |
| **Fatal write error (e.g., `EPIPE`, `EBADF`, zero-byte return)** | Sets `ctx->write_failed = 1` (`src/writer.c:89, 95`), breaks out of `drain_contiguous_pending` (`L160`), calls `bounded_queue_shutdown(ctx->in_queue)` (`L240`), and exits `writer_thread`. | `clear_pending_list(&pending_head)` frees all buffered out-of-order chunks (`src/writer.c:252`). `drain_and_destroy_queue` frees any chunks left in `q1`/`q2` (`src/main.c:537-538`). `main()` exits `1`. |
| **`SIGUSR1` on worker 0 (`W > 1`, failover)** | `sigusr1_handler` sets `volatile sig_atomic_t sigusr1_triggered = 1` (`src/worker.c:14-19`). Worker 0 pushes a replacement EOF sentinel (`UINT64_MAX`, `src/worker.c:89`) and exits cleanly while peer workers drain the remaining stream. | Replacement sentinel preserves `sentinels_received == num_workers` termination in `writer_thread`. Exit code `0`, SHA-256 intact (verified with `-w 4 -k 5` and `-k 10`). |
| **`SIGUSR1` on worker 0 (`W == 1`, abort)** | No peer worker remains, so worker 0 sets `ctx->aborted = 1` and jumps to `cleanup:` (`src/worker.c:102, 109-111`), shutting down both `q1` and `q2` and destroying any held chunk. | `main()` joins all threads, drains/destroys `q1` and `q2`, logs `"Pipeline aborted by worker signal"` (`src/main.c:553`), and exits `1`. |
| **`mmap` init failure or `msync` error** | If `q2` init fails after `q1` succeeds, `bounded_queue_destroy(&q1)` prevents queue/mutex leaks (`src/mmap_pipeline.c:262`). `msync(mapped_out, total_size, MS_SYNC)` failure sets `msync_error = 1` (`L354-L360`). | Mappings are unmapped, fds closed, queues drained and destroyed; returns `1` on error (`L374`). |

---

## 5. Verification Summary

- Build: `make clean && make all` in Ubuntu 24.04 (`gcc 13.3.0`, `-std=c11 -Wall -Wextra -Werror -pedantic -pthread`) — 0 warnings, 0 errors.
- White-box tests with `-fsanitize=address,undefined` confirmed: non-empty `bounded_queue_destroy` safety, `Inv1` enforcement, `EAGAIN` retry on non-blocking pipes, fatal `EBADF` shutdown on both reader and writer, out-of-order reassembly, and zero leaks/UB.
- End-to-end tests confirmed SHA-256 parity across concurrent, `mmap`, sequential, `-E`, `-d`, and `-k 5` (`W=4`), plus exit code `1` on `-w 1 -k 2`.
