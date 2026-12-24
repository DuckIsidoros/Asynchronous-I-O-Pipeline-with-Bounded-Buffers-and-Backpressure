# Asynchronous I/O Pipeline with Bounded Buffers and Backpressure

> **Tài liệu tổng hợp kiến trúc & logic cốt lõi** — Thiết kế để nắm bắt toàn bộ luồng hệ thống, cấu trúc dữ liệu, bất biến đồng bộ (invariants) và các module trọng tâm phục vụ báo cáo / thuyết trình mà không cần đọc rời rạc từng file mã nguồn.

---

## 1. Tổng quan kiến trúc & Luồng hệ thống

Hệ thống là một **POSIX C Multi-threaded I/O Pipeline** giải quyết bài toán lệch tốc độ đọc/ghi (I/O rate mismatch) và phình bộ nhớ không kiểm soát (unbounded RSS growth) bằng:
1. **Bounded Circular Buffers (`q1`, `q2`)** kết hợp **Backpressure** (`pthread_cond_wait` trên `not_full` / `not_empty`).
2. **Strict Single Ownership ($\mathbf{Inv}4$)** qua con trỏ kép (`chunk_t **`), gán `NULL` ngay sau khi chuyển giao hoặc hủy để chống dangling pointer & double free.
3. **Hai mô hình I/O đối sánh (Dual I/O Paradigms — FR-7)**:
   - **Primary (POSIX `read(2)`/`write(2)`)**: Hỗ trợ file thường và `stdin`/`stdout` pipe, chống short I/O và `EINTR` (FR-4).
   - **Secondary (`mmap(2)`, cờ `-M`)**: Ánh xạ file nguồn (`MAP_PRIVATE`, `PROT_READ`) và file đích (`ftruncate` + `MAP_SHARED`, `PROT_READ | PROT_WRITE`) kết hợp `msync(..., MS_SYNC)`.
4. **Observability & Adversarial Fault Injection**: Đo stall time (nanoseconds), max occupancy, Peak RSS (`getrusage`), `/proc/self/io` xuất ra CSV (`-m`), cùng bộ giả lập lỗi nội bộ (`-d` egress delay, `-E` mock `EINTR`/short-write, `-k` deterministic `SIGUSR1`).

### Sơ đồ Pipeline End-to-End

```text
[Input (fd_in / mmap)]
        │
        ▼
  [Reader Thread] ──(FR-4 read loop / mmap slice)──▶ [Queue 1 (q1: cap Q)]
                                                            │  ▲ (Backpressure: not_full)
                                                            ▼  │
                                                  [Worker Pool (W threads)]
                                                            │  ▲
                                                            ▼  │
[Output (fd_out / mmap)] ◀──(In-order commit)──── [Queue 2 (q2: cap Q)]
        ▲
        │
  [Writer Thread] ──(FR-4 write loop + mock wrapper / mmap offset write)
```

---

## 2. Cây thư mục dự án (Project Tree)

*(Đã lược bỏ file object `.o`, dependency `.d`, và binary trong `build/`)*

```text
.
├── Makefile                      # Build chuẩn C11: -std=c11 -Wall -Wextra -Werror -pedantic -pthread
├── run_tests.sh                  # Suite kiểm thử tự động (Test 1–9d + Utility checksum tests)
├── include/
│   ├── common.h                  # Contract chunk_t + assertions (assert_chunk_valid, assert_single_ownership)
│   ├── bounded_queue.h           # Contract bounded_queue_t + queue_telemetry_t
│   ├── reader.h                  # Context & API cho Reader stage
│   ├── worker.h                  # Context & API cho Worker pool + handler SIGUSR1
│   ├── writer.h                  # Context & API cho Writer stage + cờ fault injection
│   ├── mmap_pipeline.h           # API cho secondary I/O paradigm (mmap)
│   └── telemetry.h               # Struct process_telemetry_t & API xuất CSV
├── src/
│   ├── main.c                    # Pipeline supervisor, parse CLI args, khởi tạo/join/cleanup threads
│   ├── common.c                  # Cấp phát/hủy chunk_t & EOF sentinel theo Inv4
│   ├── bounded_queue.c           # Circular buffer thread-safe + đo stall_ns & max_occupancy
│   ├── reader.c                  # Vòng lặp read(2) chống short-read/EINTR + phát tán W sentinels
│   ├── worker.c                  # Worker loop + xử lý lỗi tập trung (goto cleanup) + SIGUSR1 handler
│   ├── writer.c                  # Vòng lặp write(2) + reorder theo seq_id + egress delay + mock EINTR/short-write
│   ├── mmap_pipeline.c           # Pipeline dùng mmap(2) + kết nối telemetry CSV
│   ├── telemetry.c               # Thu thập getrusage + /proc/self/io và ghi CSV
│   └── technical.md              # Tài liệu đặc tả kỹ thuật chi tiết từng module
├── scripts/
│   ├── generate_data.py          # Tạo dữ liệu nhị phân test kèm sidecar .sha256
│   ├── verify_checksum.py        # Kiểm tra toàn vẹn SHA-256
│   └── plot_benchmarks.py        # Script vẽ biểu đồ benchmark
└── report/
    ├── report 2.md               # Báo cáo xác minh Stage Failure Isolation & Clean Buffer Reclamation
    ├── benchmark_analysis.md     # Báo cáo phân tích benchmark
    └── spec_and_invariants.md    # Đặc tả bất biến hệ thống
```

---

## 3. Các bất biến & Điểm nhấn thiết kế (Khi thuyết trình)

1. **$\mathbf{Inv}1$ (Bounded Capacity & Backpressure):**
   - `0 <= q->count <= q->capacity` được kiểm tra bằng `assert_inv1(q)` trước và sau mỗi thao tác `push`/`pop`.
   - Khi `q2` đầy (Writer chậm do `-d`), Workers bị block ở `q2.not_full` $\to$ `q1` đầy theo $\to$ Reader bị block ở `q1.not_full`. Backpressure lan truyền tự nhiên, Peak RSS giữ ổn định.
2. **$\mathbf{Inv}4$ (Strict Single Ownership):**
   - Mọi hàm nhận quyền sở hữu (`bounded_queue_push`, `chunk_destroy`) đều nhận `**ref` và gán `*ref = NULL` trước khi trả về, kèm `assert_single_ownership`.
3. **FR-1 & FR-5 (Deterministic Tombstone / EOF Sentinel Shutdown):**
   - Reader tạo đúng `W` (`num_workers`) sentinel (`is_eof = true, data = NULL, size = 0`) đẩy vào `q1`.
   - Mỗi Worker khi pop phải sentinel sẽ đẩy tiếp 1 sentinel sang `q2` rồi thoát.
   - Writer chỉ thoát khi nhận đủ `W` sentinel **và** danh sách chờ `pending_head == NULL`.
4. **FR-4 (Short I/O & `EINTR` Hardening):**
   - Không bao giờ tin tưởng 1 lần gọi `read(2)`/`write(2)` sẽ truyền đủ byte. Cả Reader và Writer đều dùng vòng lặp cộng dồn offset (`buf + bytes_transferred`), retry ngay nếu `errno == EINTR`.
5. **In-Order Egress Commit (Tránh xáo trộn dữ liệu khi $W > 1$):**
   - **POSIX mode**: Writer giữ `expected_seq_id`. Chunk đến sớm hơn thứ tự được chèn vào `pending_head` (danh sách liên kết sắp xếp tăng dần theo `seq_id`) và xả ngay khi các chunk đứng trước hoàn tất.
   - **`mmap` mode**: Writer ghi thẳng bằng `memcpy(mapped_out + chunk->seq_id * chunk_size, ...)` nên các chunk tự động nằm đúng vị trí mà không cần buffer chờ.

---

## 4. Chi tiết các file logic cốt lõi

### A. `include/common.h` & `src/common.c` — Đơn vị dữ liệu & Quyền sở hữu
* **Struct `chunk_t`:** `{ uint8_t *data; size_t capacity; size_t size; uint64_t seq_id; bool is_eof; }`.
* **API chính:**
  - `chunk_create(capacity, seq_id)`: Cấp phát `chunk_t` và buffer `data`.
  - `chunk_create_sentinel(seq_id)`: Tạo EOF tombstone (`is_eof = true, data = NULL, capacity = 0, size = 0`).
  - `chunk_destroy(chunk_t **chunk_ref)`: Giải phóng `data` + `chunk`, gán `*chunk_ref = NULL`, kiểm tra `assert_single_ownership`.

### B. `include/bounded_queue.h` & `src/bounded_queue.c` — Hàng đợi vòng & Đo stall
* **Cấu trúc:** Mảng vòng `pipeline_block_t **slots` với `head`, `tail`, `count`, `capacity`, `is_shutdown`, `pthread_mutex_t lock`, `pthread_cond_t not_full`, `not_empty`.
* **Telemetry tích hợp:** Đo `producer_stall_ns` (thời gian block ở `not_full`), `consumer_stall_ns` (thời gian block ở `not_empty`) bằng `clock_gettime(CLOCK_MONOTONIC, ...)`, và `max_occupancy`.
* **API chính:**
  - `bounded_queue_init`, `bounded_queue_push`, `bounded_queue_pop`, `bounded_queue_shutdown` (broadcast đánh thức toàn bộ thread), `bounded_queue_destroy` (dọn sạch mọi slot còn sót nếu shutdown sớm), `bounded_queue_get_telemetry`.

### C. `include/reader.h` & `src/reader.c` — Giai đoạn nạp dữ liệu (Ingest)
* **`reader_thread(void *arg)`:**
  - Đọc liên tục từ `fd_in` vào `chunk->data` bằng vòng lặp `read(2)` (retry khi `EINTR`, dừng khi đủ `chunk_size` hoặc `n == 0` EOF).
  - Nếu đọc được `bytes_read > 0`, gán `seq_id++` và push vào `q1`. Nếu gặp EOF tại ranh giới chunk (`bytes_read == 0`), hủy chunk rỗng ngay.
  - Cuối luồng: gửi đúng `num_workers` EOF sentinels vào `q1`.

### D. `include/worker.h` & `src/worker.c` — Worker Pool & Fault Isolation
* **`worker_thread(void *arg)`:**
  - Pop từ `q1`, chạy `transform` (hoặc `default_transform`), push sang `q2`.
  - **Single convergence cleanup (`goto cleanup`)**: Nếu `bounded_queue_push` thất bại, gọi `bounded_queue_shutdown` cho cả `in_queue` và `out_queue`, hủy chunk đang giữ và thoát sạch.
  - **Deterministic `SIGUSR1` (`-k <n>`):** Cài handler qua `worker_install_sigusr1_handler()`. Khi `worker_id == 0` xử lý đủ `kill_after_chunks`, gọi `pthread_kill(pthread_self(), SIGUSR1)`. Nếu `num_workers > 1`, worker 0 đẩy 1 sentinel sang `q2` và thoát để các worker còn lại xử lý nốt dữ liệu (0 mất mát, 0 deadlock).

### E. `include/writer.h` & `src/writer.c` — Giai đoạn xuất dữ liệu (Egress) & Injectors
* **`writer_thread(void *arg)`:**
  - Pop từ `q2`, đếm sentinel tới khi đủ `num_workers` và `pending_head == NULL`.
  - Sắp xếp và xả các chunk theo đúng thứ tự `expected_seq_id` (`insert_pending_chunk`, `drain_contiguous_pending`).
  - **Adversarial Injectors:**
    - `apply_egress_delay(egress_delay_us)`: `nanosleep` trước mỗi chunk ghi (`-d`).
    - `mock_write_wrapper(...)`: Giả lập `EINTR` mỗi lần gọi thứ 3 và cắt lát ghi tối đa `64` bytes/lần (`-E`) để kiểm chứng vòng lặp `write(2)` FR-4.

### F. `include/mmap_pipeline.h` & `src/mmap_pipeline.c` — Secondary I/O Paradigm (FR-7)
* **`run_mmap_pipeline(...)`:**
  - Kiểm tra regular seekable file (`S_ISREG`); xử lý riêng file rỗng `0` byte (không gọi `mmap(..., 0, ...)`).
  - Map đầu vào (`PROT_READ, MAP_PRIVATE`) và đầu ra sau `ftruncate` (`O_RDWR`, `PROT_READ | PROT_WRITE, MAP_SHARED`).
  - `mmap_reader_thread` cắt slice vào `q1`; tái sử dụng `worker_thread`; `mmap_writer_thread` (có hỗ trợ `-d`) `memcpy` vào `seq_id * chunk_size`; kết thúc gọi `msync(..., MS_SYNC)` + `munmap`.
  - Thu thập `q1_stats`, `q2_stats`, `process_stats` và xuất CSV qua `telemetry_export_csv` tương thích 100% với luồng POSIX.

### G. `include/telemetry.h` & `src/telemetry.c` — Thu thập & Xuất số liệu
* `telemetry_collect_process`: Đọc `ru_maxrss` từ `getrusage(RUSAGE_SELF, ...)` và `rchar`, `wchar`, `read_bytes`, `write_bytes` từ `/proc/self/io`.
* `telemetry_export_csv`: Ghi nối (append) 14 cột vào file CSV (tự động ghi header nếu file mới):
  `workers,queue_capacity,chunk_size,q1_max_occupancy,q2_max_occupancy,q1_producer_stall_ns,q1_consumer_stall_ns,q2_producer_stall_ns,q2_consumer_stall_ns,max_rss_kb,rchar,wchar,read_bytes,write_bytes`.

### H. `src/main.c` — Bộ điều phối (Pipeline Supervisor)
* Parse CLI flags (`"i:o:w:q:b:m:Md:Ek:h"`), cài handler `SIGUSR1`, điều phối giữa POSIX pipeline hoặc `run_mmap_pipeline` (khi có `-M`), `pthread_join` tuần tự Reader $\to$ Workers $\to$ Writer, xuất telemetry và gọi `drain_and_destroy_queue` dọn sạch queue.

---

## 5. Build, Giao diện CLI & Kiểm thử

### Biên dịch
```bash
make clean && make
```

### Các tùy chọn CLI (`./build/pipeline`)
| Cờ | Ý nghĩa | Mặc định |
| :--- | :--- | :--- |
| `-i <path>` | File đầu vào (`-` hoặc bỏ trống = `stdin`) | `stdin` |
| `-o <path>` | File đầu ra (`-` hoặc bỏ trống = `stdout`) | `stdout` |
| `-w <num>` | Số lượng Worker threads ($W$) | `4` |
| `-q <cap>` | Dung lượng mỗi Bounded Queue ($K$) | `16` |
| `-b <size>` | Kích thước chunk (bytes) | `65536` |
| `-m <csv>` | Đường dẫn file CSV xuất telemetry | *(tắt)* |
| `-M` | Chạy chế độ **Memory-Mapped (`mmap`)** thay cho POSIX `read`/`write` | *(tắt)* |
| `-d <us>` | **Egress delay**: ngủ `<us>` microsecond mỗi chunk ở Writer | `0` |
| `-E` | **Mock fault**: bật giả lập `EINTR` + short-write (`<= 64B`) ở Writer | *(tắt)* |
| `-k <n>` | **Deterministic `SIGUSR1`**: bắn `SIGUSR1` vào worker 0 sau `n` chunks | `0` |

### Chạy bộ kiểm thử tự động
```bash
./run_tests.sh
```
Bao gồm đầy đủ:
- **Test 1 – 7 (POSIX mode):** File 0B, file nhỏ `< 1 chunk`, đúng biên `64 KiB`, đa chunk ($W=1,2,4,8$), backpressure ($Q=2$), stress 10 MiB, `stdin -> stdout`.
- **Test 8a – 8d (`mmap` mode `-M`):** File 0B, file nhỏ, đa chunk dưới backpressure + xuất telemetry CSV.
- **Test 9a – 9d (Adversarial Injectors):** Egress delay (`-d 500`), mock `EINTR`/short-write (`-E`), deterministic `SIGUSR1` (`-k 5`), và kết hợp cả 3 (`-d 200 -E -k 5`) — toàn bộ đều khớp **SHA-256 100%** và sạch lỗi bộ nhớ dưới **AddressSanitizer + UBSan**.
