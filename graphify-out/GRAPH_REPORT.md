# Graph Report - Asynchronous-I-O-Pipeline-with-Bounded-Buffers-and-Backpressure  (2026-12-12)

## Corpus Check
- 27 files · ~9,109 words
- Verdict: corpus is large enough that graph structure adds value.
- Unclassified: 8 file(s) not represented in the graph (top: .o 6, (none) 2)

## Summary
- 176 nodes · 329 edges · 14 communities (7 shown, 7 thin omitted)
- Extraction: 78% EXTRACTED · 22% INFERRED · 0% AMBIGUOUS · INFERRED: 73 edges (avg confidence: 0.87)
- Token cost: 0 input · 0 output

## Graph Freshness
- Built from commit: `5851bb47`
- Run `git rev-parse HEAD` and compare to check if the graph is stale.
- Run `graphify update .` after code changes (no API cost).

## Community Hubs (Navigation)
- Environment Setup & Reproduction Guide
- bounded_queue.c
- Technical Documentation
- chunk_destroy
- verify_checksum.py
- writer.c
- Verification Results
- build.sh
- README.md

## God Nodes (most connected - your core abstractions)
1. `chunk_destroy()` - 14 edges
2. `assert_chunk_valid()` - 13 edges
3. `worker_thread()` - 13 edges
4. `Environment Setup & Reproduction Guide` - 13 edges
5. `bounded_queue_push()` - 11 edges
6. `assert_single_ownership()` - 10 edges
7. `bounded_queue_pop()` - 10 edges
8. `writer_thread()` - 9 edges
9. `Technical Documentation` - 9 edges
10. `bounded_queue_shutdown()` - 8 edges

## Surprising Connections (you probably didn't know these)
- `1. Static Constraint Verification` --references--> `worker_thread()`  [INFERRED]
  report/report 2.md → src/worker.c
- `2. Main Thread Lifecycle Barrier & Queue Draining (`src/main.c`)` --references--> `bounded_queue_shutdown()`  [INFERRED]
  report/report 2.md → src/bounded_queue.c
- `1. Stage Failure Isolation & Error Convergence (`src/worker.c`)` --references--> `worker_thread()`  [INFERRED]
  report/report 2.md → src/worker.c
- `Module APIs` --references--> `assert_chunk_valid()`  [INFERRED]
  src/technical.md → include/common.h
- `Module APIs` --references--> `assert_single_ownership()`  [INFERRED]
  src/technical.md → include/common.h

## Import Cycles
- None detected.

## Communities (14 total, 7 thin omitted)

### Community 0 - "Environment Setup & Reproduction Guide"
Cohesion: 0.05
Nodes (38): 10.1 Environment Reproduction, 10.2 Nondeterministic Test Data, 10.3 Limited Utility Test Coverage, 10.4 SHA-256 Security Limitations, 10.5 Repository Access, 10. Known Limitations, 11.1 Check Git Formatting, 11.2 Validate Bash Syntax (+30 more)

### Community 1 - "bounded_queue.c"
Cohesion: 0.15
Nodes (19): 1. Stage Failure Isolation & Error Convergence (`src/worker.c`), 2. Main Thread Lifecycle Barrier & Queue Draining (`src/main.c`), 3. Queue Buffer Cleanup & Shutdown Guarantees (`src/bounded_queue.c` & `include/bounded_queue.h`), Detailed Code Changes & Design, assert_inv1(), bounded_queue_destroy(), bounded_queue_get_telemetry(), bounded_queue_init() (+11 more)

### Community 3 - "Technical Documentation"
Cohesion: 0.08
Nodes (23): 1. Overview, 2. Common Pipeline Primitive (`chunk_t`), 3. Bounded Queue (`bounded_queue_t`), 4. Worker Stage (`worker.c`), 5. Reader Stage (`reader.c`), 6. Writer Stage (`writer.c`), 7. Pipeline Supervisor (`main.c`), 8. Memory-Mapped Secondary I/O Pipeline (`mmap_pipeline.c`) (+15 more)

### Community 4 - "chunk_destroy"
Cohesion: 0.28
Nodes (13): assert_chunk_valid(), assert_single_ownership(), chunk_create(), chunk_create_sentinel(), chunk_destroy(), mmap_reader_thread(), mmap_writer_thread(), reader_thread() (+5 more)

### Community 5 - "verify_checksum.py"
Cohesion: 0.24
Nodes (7): run_check(), run_mmap_check(), run_tests.sh script, main(), calculate_sha256(), main(), read_sidecar()

### Community 6 - "writer.c"
Cohesion: 0.44
Nodes (5): clear_pending_list(), drain_contiguous_pending(), insert_pending_chunk(), write_chunk_payload(), writer_thread()

### Community 7 - "Verification Results"
Cohesion: 0.25
Nodes (7): 1. Static Constraint Verification, 2. Build Verification, 3. Dynamic Analysis & Sanitizer Verification, 4. End-to-End Functional Test Suite (`run_tests.sh`), Executive Summary, Verification and Implementation Report: Stage Failure Isolation & Clean Buffer Reclamation, Verification Results

## Knowledge Gaps
- **7 thin communities (<3 nodes) omitted from report** — run `graphify query` to explore isolated nodes.

## Suggested Questions
_Questions this graph is uniquely positioned to answer:_

- **Why does `worker_thread()` connect `chunk_destroy` to `bounded_queue.c`, `main.c`, `Verification Results`?**
  _High betweenness centrality (0.078) - this node is a cross-community bridge._
- **Are the 12 inferred relationships involving `chunk_destroy()` (e.g. with `assert_chunk_valid()` and `assert_single_ownership()`) actually correct?**
  _`chunk_destroy()` has 12 INFERRED edges - model-reasoned connections that need verification._
- **Should `Environment Setup & Reproduction Guide` be split into smaller, more focused modules?**
  _Cohesion score 0.05128205128205128 - nodes in this community are weakly interconnected._
- **Why does `chunk_destroy()` connect `chunk_destroy` to `bounded_queue.c`, `Technical Documentation`, `writer.c`?**
  _High betweenness centrality (0.046) - this node is a cross-community bridge._
- **Are the 11 inferred relationships involving `assert_chunk_valid()` (e.g. with `chunk_create()` and `chunk_create_sentinel()`) actually correct?**
  _`assert_chunk_valid()` has 11 INFERRED edges - model-reasoned connections that need verification._
- **Should `bounded_queue.c` be split into smaller, more focused modules?**
  _Cohesion score 0.1455026455026455 - nodes in this community are weakly interconnected._
- **Are the 10 inferred relationships involving `worker_thread()` (e.g. with `1. Stage Failure Isolation & Error Convergence (`src/worker.c`)` and `1. Static Constraint Verification`) actually correct?**
  _`worker_thread()` has 10 INFERRED edges - model-reasoned connections that need verification._