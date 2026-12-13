# Technical Specification & System Design: Asynchronous I/O Pipeline with Bounded Buffers and Backpressure

This specification outlines the architecture, concurrency primitives, fault-handling semantics, and evaluation framework for Project 11: Asynchronous I/O Pipeline with Bounded Buffers and Backpressure.

## 1. Core Operating System Principles & Problem Statement

### 1.1 The Root Problem: Rate Mismatch in I/O Pipelines

In modern operating systems, input/output operations span storage devices, network interfaces, and processing pipelines that operate at vastly different bandwidths and latencies. When an upstream producer (e.g., a fast NVMe sequential read) generates records faster than downstream processing threads or an output sink (e.g., a throttled network socket or slow disk write) can ingest them, the system experiences rate mismatch.

Without explicit flow control, buffering between stages defaults to unbounded allocation. Because application heap memory is backed by virtual memory pages managed by the OS kernel, unconstrained buffering causes the process resident set size (RSS) to balloon. When memory allocations exceed available physical RAM, the operating system's page-replacement algorithm triggers high page-fault rates, drives the system into swap thrashing, or invokes the Out-Of-Memory (OOM) killer to terminate the process.

### 1.2 Backpressure and Flow Control

**Backpressure** is a flow-control signal propagated upstream from a congested consumer to a producer, forcing the producer to halt or slow down until capacity frees up.

- **Analogy:** Consider an assembly line where workers pack items into crates. If the loading dock slows down, the floor fills up. Instead of stacking crates infinitely until the room collapses, workers stop placing items on the belt once the holding racks are full. The conveyor physically stalls the upstream station. The analogy stops being accurate because software threads do not physically collide; they yield execution to the OS scheduler and enter blocked sleep states.
- **Bounded Queues:** In an operating system, backpressure is enforced by placing hard limits on queue capacity ($N$ slots or $B$ bytes) and using synchronization primitives to block the producing thread when the limit is reached.

## 2. System Architecture & Buffer Ownership Model

The system implements a multi-stage producer-consumer pipeline designed for high-throughput batch ingestion (e.g., chunked file copying, log ingestion, or block hashing).

```
+--------------------+        Bounded Queue 1        +----------------------+        Bounded Queue 2        +--------------------+
|    Ingest Stage    | ----[Capacity = N slots]----> | Worker Stage (Pool)  | ----[Capacity = M slots]----> |    Output Stage    |
| (Async/Block Read) |                               | (Transforms/Hashes)  |                               | (Async/Block Write)|
+--------------------+                               +----------------------+                               +--------------------+
```

### 2.1 Pipeline Stages

1. **Ingest Stage (Reader Thread):** Reads fixed-size or delimited byte blocks from the input file descriptor (`fd_in`) into allocated buffer descriptors.
2. **Transform Stage (Worker Pool):** Consists of $W$ parallel worker threads that dequeue blocks, execute computational transforms (such as SHA-256 block hashing or record parsing), and forward processed blocks downstream.
3. **Egress Stage (Writer Thread):** Dequeues transformed blocks and flushes them to the destination file descriptor (`fd_out`) in correct stream order.

### 2.2 Buffer Lifecycle and Strict Single Ownership

To avoid data races, double frees, or stale references without garbage collection, the pipeline enforces **strict single-ownership transfer** across stages:

- **Allocation:** Buffers are pre-allocated at startup in a bounded freelist/pool of size $K = N + M + 2W$ to prevent runtime heap fragmentation.
- **Ownership Invariants:**
  - At any discrete point in time $t$, exactly one entity (Ingest, Worker $i$, Egress, or the Freelist) holds write access to a given buffer block.
  - Passing a buffer pointer through a queue constitutes a complete transfer of ownership. The sending thread must clear its local reference immediately upon a successful enqueue.
  - The egress thread releases the buffer descriptor back to the central freelist only after data is committed to the OS page cache or storage device.

### 2.3 Bounded Queue State Machine & Synchronization

Each inter-stage queue is implemented as a circular ring buffer protected by synchronization primitives:

- **Storage Invariant:** At all times, $0 \le \text{queue\_size} \le \text{MAX\_CAPACITY}$.
- **Synchronization Primitives:**
  - A `pthread_mutex_t` serializes enqueue and dequeue index manipulations.
  - A condition variable `not_full` suspends producers when $\text{queue\_size} == \text{MAX\_CAPACITY}$.
  - A condition variable `not_empty` suspends consumers when $\text{queue\_size} == 0$.
  - An atomic `is_shutdown` flag signals stage termination across threads.

C

```
typedef struct {
    uint64_t sequence_id;
    size_t payload_len;
    uint8_t *data;
} pipeline_block_t;

typedef struct {
    pipeline_block_t *slots;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
    bool is_shutdown;
    pthread_mutex_t lock;
    pthread_cond_t not_full;
    pthread_cond_t not_empty;
} bounded_queue_t;
```

## 3. OS Edge Cases, Partial I/O, & Fault Resilience

Production pipelines interact directly with POSIX system call mechanics, requiring defensive handling for non-ideal conditions.

### 3.1 Short Reads and Short Writes

The OS kernel does not guarantee that a `read(2)` or `write(2)` call will transfer all requested bytes in a single operation. Storage interrupts, non-blocking descriptors, socket buffer constraints, or pipe capacities can yield partial I/O ($0 < \text{returned\_bytes} < \text{requested\_bytes}$).

- **Invariant:** Every system read and write must be wrapped in an iterative loop that advances buffer offsets until the requested size is satisfied or end-of-file (EOF) is encountered.

C

```
ssize_t robust_read_exact(int fd, uint8_t *dest, size_t target_len){
    size_t total_read = 0;
    while (total_read < target_len) {
        ssize_t n = read(fd, dest + total_read, target_len - total_read);
        if (n == 0) break; /* Clean EOF encountered */
        if (n < 0) {
            if (errno == EINTR) continue; /* Interrupted by signal, retry */
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                /* Non-blocking descriptor: wait via epoll/poll before retry */
                continue;
            }
            return -1; /* Fatal I/O error */
        }
        total_read += (size_t)n;
    }
    return (ssize_t)total_read;
}
```

### 3.2 Interrupted System Calls (`EINTR`)

A thread blocked inside a blocking `read`, `write`, or `futex` call may be interrupted by a process signal (e.g., `SIGINT`, `SIGTERM`, `SIGCHLD`). The kernel aborts the call with return value `-1` and sets `errno = EINTR`.

- The pipeline handles `EINTR` by retrying the call rather than aborting, preserving data continuity.

### 3.3 Worker Failure, Clean Cancellation, and Shutdown Sequence

To prevent deadlock or stranded records when pipeline stages terminate or crash:

1. **End-of-Stream Propagation:** When the reader thread reaches EOF, it pushes a sentinel "Tombstone" item onto `Queue 1` for each active worker thread and exits cleanly.
2. **Worker Termination:** Each worker thread, upon dequeuing its designated tombstone, flushes its in-progress work to `Queue 2`, pushes a single downstream tombstone to `Queue 2`, and joins the main supervisor.
3. **Cancellation Under Error:** If a worker encounters an unrecoverable failure (e.g., corrupted record or checksum failure), it sets an atomic pipeline cancel token (`atomic_bool pipeline_aborted = true`) and broadcasts on all condition variables (`pthread_cond_broadcast`). Threads wake up, discard uncommitted buffers back to the freelist, and exit gracefully to prevent deadlocks or orphan processes.

## 4. Comparative I/O Strategies

The project evaluates two distinct platform I/O architectures to examine kernel-user transition overhead and context-switching costs.

| **Feature / Metric**   | **Strategy A: Synchronous Blocking I/O + Thread Pool**                                | **Strategy B: Non-Blocking Event-Driven / Asynchronous I/O**                                 |
| ---------------------- | ------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------- |
| **Mechanisms**         | POSIX `read(2)`, `write(2)`, standard `pthreads`                                      | POSIX `O_NONBLOCK` + Linux `epoll(7)` (or modern `io_uring`)                                 |
| **Kernel Transitions** | 1 syscall per I/O boundary (read/write), frequent thread context switches.            | Batch submission/retrieval; minimal context switching; event loop notifies readiness.        |
| **Memory Overhead**    | Requires separate thread stacks (e.g., 2MB to 8MB per thread).                        | Single stack per core; shared ring buffer (e.g., submission/completion rings in `io_uring`). |
| **Complexity**         | Simple, intuitive control flow; debugging relies on standard stack traces.            | Complex state machines; handles partial operations across event loop iterations.             |
| **Primary Bottleneck** | Thread preemption, context-switch latency, and cache misses under high thread counts. | Asynchronous coordination overhead and complexity of ordering state preservation.            |

_Note on memory mapping (`mmap`):_ A memory-mapped file alternative maps file ranges to user address space via page tables. While eliminating read/write system calls, page faults (minor and major) still trap into the kernel synchronously when pages are not present in physical frames.

## 5. Observability and Instrumentation Subsystem

To distinguish ordinary pipeline processing from stalls and diagnose performance bottlenecks, the runtime logs structured metrics to a telemetry ring buffer:

1. **Queue Occupancy Monitoring:**
   - Instantaneous sample: $\text{utilization} = \frac{\text{count}}{\text{capacity}} \times 100\%$.
   - High sustained occupancy in `Queue 1` indicates that worker threads are compute-bound. High sustained occupancy in `Queue 2` indicates that the egress sink is I/O-bound.
2. **Backpressure Stall Metrics:**
   - `stall_time_producer_ns`: Cumulative nanoseconds the reader thread spent sleeping in `pthread_cond_wait(&not_full)`.
   - `stall_time_consumer_ns`: Cumulative nanoseconds workers spent sleeping in `pthread_cond_wait(&not_empty)`.
3. **Kernel and Process Resource Accounting:**
   - Using `getrusage(RUSAGE_SELF, ...)`:
     - `ru_utime` vs. `ru_stime`: Distinguishes user-space processing time from kernel-space I/O routines.
     - `ru_nvcsw` vs. `ru_nivcsw`: Distinguishes voluntary context switches (thread blocked on empty/full queue or I/O) from involuntary context switches (scheduler quantum preemption).
   - Using Linux `/proc/[pid]/io`: Measures exact storage bytes transferred (`read_bytes`, `write_bytes`) and cancelled write operations.

## 6. Experimental Evaluation & Benchmark Suite

The evaluation suite validates pipeline invariants across varying workloads and failure scenarios.

```
Experimental Variable Matrix
+------------------------------------+---------------------------------------+
| Independent Variables (Tunables)   | Measured Dependent Variables          |
+------------------------------------+---------------------------------------+
| Bounded Queue Size: [2, 16, 64, 512]| Throughput: MegaBytes per second      |
| Worker Threads:     [1, 2, 4, 8, 16]| P99 End-to-End Latency per Block      |
| I/O Latency Injected: (tc/dd delays)| Memory Usage: Peak RSS (MB)           |
| Block Size:         [4KB, 64KB, 1MB]| Voluntary Context Switch Rate         |
+------------------------------------+---------------------------------------+
```

### 6.1 Benchmark Scenarios

- **Test 1: Saturated Producer (Fast Read, Slow Compute):**
  - _Configuration:_ Direct RAM-backed `/dev/shm` source read; synthetic sleep/spin added to workers; egress to null sink.
  - _Hypothesis:_ `Queue 1` remains at 100% capacity. Producer stall time increases linearly with data volume. Process RSS remains clamped at exactly the bounded buffer ceiling.
- **Test 2: Saturated Consumer (Fast Compute, Slow Egress):**
  - _Configuration:_ Fast reader, multi-core worker pool, output redirected to a throttled disk mount (configured using Linux `cgroups-v2` I/O throttles or a low-bandwidth loopback interface).
  - _Hypothesis:_ Backpressure ripples backward: `Queue 2` fills completely, blocking workers, which in turn causes `Queue 1` to fill and forces the reader thread into sleep states.
- **Test 3: Fault Injection (Worker Crash & Short Writes):**
  - _Configuration:_ Fault injector randomly issues `SIGUSR1` to a worker thread and injects mock partial writes (`EINTR` and truncated byte returns) into `fd_out`.
  - _Hypothesis:_ The pipeline completes without duplicate or missing blocks. Data integrity across input and output files produces identical SHA-256 digests.

## 7. Submission Package & Oral Defense Readiness

### 7.1 Minimum Final Submission Package

1. **Source Code & Build System:** Clean Makefile or CMake project; builds under strict flags (`Wall -Wextra -Werror -pedantic -pthread`) on a clean Ubuntu LTS virtual machine.
2. **Automated Test Suite:** Shell/Python harness running functional tests, stress workloads, and fault-injection suites with reproducible output.
3. **Telemetry Logs:** Raw benchmark output files containing timestamped counters, latencies, and system-call distributions.
4. **Technical Report:** Documenting architectural invariants, trade-offs between blocking and non-blocking I/O, backpressure bounds, and evaluation charts.

### 7.2 Reproduction & Defense Checklist

- **Clean VM Verification:** Can clone the repository into a fresh Ubuntu LTS VM and execute `./build.sh && ./run_tests.sh` with zero manual configuration or missing package errors.
- **Invariant Articulation:** Every team member must be prepared to articulate the buffer ownership lifecycle, explain why unbounded pipelines crash via memory exhaustion, describe how condition variables interface with kernel futexes, and trace how a short write is resumed without silent data corruption.

## 8. Scores Deconstruction:

**System Design and OS Reasoning (20%)**
• **Buffer Ownership & Invariants:** Clearly define and enforce the exact lifecycle and single-ownership transfer of each buffer between stages.  
• **Bounded Flow Control:** Implement bounded queues between stages and explicitly define how synchronization primitives (mutexes, condition variables) enforce backpressure to keep memory usage bounded.  
• **OS Concept Mapping:** Accurately map user-space concepts to kernel mechanisms, including blocking vs. nonblocking calls, system-call interruption, and thread scheduling.  
• _Avoid hard failure:_ Ensure every team member can explicitly state the system invariants and explain the underlying OS mechanisms used.  
**Implementation Correctness (20%)**
• **Dual Implementation:** Implement both a baseline blocking version and a concurrent version with bounded queues.  
• **Two I/O Strategies:** Implement and compare two platform I/O models (e.g., blocking I/O vs. nonblocking/event-driven I/O or buffered vs. memory-mapped files).  
• **POSIX Edge Cases:** Correctly handle short reads and short writes via iterative loops, handle EOF, and retry interrupted system calls (`EINTR`).  
• **Clean Termination:** Implement clean cancellation and shutdown sequences without losing or duplicating accepted records, and free all allocated resources.  
• _Avoid hard failure:_ Ensure edge cases and race conditions are fully handled, not just the "happy path" demo.  
**Fault and Adversarial Evaluation (15%)**
• **Injected Stage Failure:** Include a deterministic failure injection scenario (such as worker thread termination or simulated output stalls) and demonstrate correct recovery.  
• **Partial I/O Stress:** Create reproducible stress workloads that induce partial reads/writes and slow consumers.  
• **Negative/Edge-Case Testing:** Design automated negative tests intended to challenge your own design assumptions.  
• _Avoid hard failure:_ Provide a reproducible failing baseline before mitigation, and ensure all tests terminate within bounded time limits.  
**Observability and Evidence (15%)**
• **Raw Metric Collection:** Instrument the pipeline to collect structured metrics: throughput, end-to-end latency, queue occupancy over time, CPU usage, memory usage (RSS), and I/O wait indicators.  
• **Evidence-Based Explanation:** Prove backpressure and failure recovery using raw logs, state traces, and counter deltas rather than narrative claims or uninstrumented screenshots.  
• _Avoid hard failure:_ Back every claim with structured traces and raw measurement logs.  
**Performance and Overhead (10%)**
• **Multi-Variable Experiments:** Benchmark the pipeline across systematically varied parameters: buffer sizes, worker thread counts, and input/output speeds.  
• **Methodology & Trade-offs:** Run repeated trials, compute statistics (e.g., averages, latency percentiles), and explain the observed throughput vs. latency trade-offs and measurement limitations.  
• _Avoid hard failure:_ Avoid single runs or incomparable test configurations.  
**Safety and Isolation Discipline (10%)**
• **Resource Caps:** Enforce hard memory and execution limits so the pipeline cannot exhaust host RAM or CPU if queues stall.  
• **Non-Destructive Defaults:** Confine all file reads, writes, and test scripts strictly to designated lab directories without modifying external system files.  
• _Avoid hard failure:_ Prevent runaway allocations or leftover orphan threads/processes after test execution.  
**Reproducibility and Oral Defense (10%)**
• **Clean-VM Reproduction:** Ensure build scripts and automated test suites execute on a fresh Ubuntu LTS VM without manual interventions or undocumented dependencies.  
• **Individual Oral Defense:** Every team member must independently explain blocking vs. nonblocking I/O, buffering, backpressure, synchronization, and the causes of memory exhaustion without flow control.  
• _Avoid hard failure:_ Every team member must demonstrate mastery of their own implementation and be able to rebuild the code from scratch.
