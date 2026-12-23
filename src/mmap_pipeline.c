#define _POSIX_C_SOURCE 200809L

#include "mmap_pipeline.h"
#include "bounded_queue.h"
#include "common.h"
#include "queue_trace.h"
#include "telemetry.h"
#include "worker.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Context for the mmap reader thread slicing mapped input into queue chunks.
typedef struct
{
    const uint8_t *mapped_in;
    size_t total_size;
    size_t chunk_size;
    bounded_queue_t *out_queue;
    size_t num_workers;
    unsigned long egress_delay_us;

} mmap_reader_ctx_t;

// Context for the mmap writer thread committing processed chunks to mapped output.
typedef struct
{
    uint8_t *mapped_out;
    size_t total_size;
    size_t chunk_size;
    bounded_queue_t *in_queue;
    size_t num_workers;
    unsigned long egress_delay_us;
    FILE *latency_file;
    bool latency_failed;
} mmap_writer_ctx_t;

// Sleep for specified microseconds to simulate slow egress in mmap mode.
static void mmap_apply_egress_delay(unsigned long delay_us)
{
    if (delay_us == 0)
    {
        return;
    }
    struct timespec ts;
    ts.tv_sec = (time_t)(delay_us / 1000000UL);
    ts.tv_nsec = (long)((delay_us % 1000000UL) * 1000UL);
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
    {
    }
}

// Reader thread routine copying slices from the mmap input region into q1.
static void *mmap_reader_thread(void *arg)
{
    mmap_reader_ctx_t *ctx = (mmap_reader_ctx_t *)arg;
    assert(ctx != NULL && ctx->out_queue != NULL && ctx->chunk_size > 0 && ctx->num_workers > 0);

    uint64_t seq_id = 0;
    size_t offset = 0;

    // Partition mapped input into fixed-capacity chunks and push to q1.
    while (offset < ctx->total_size)
    {
        size_t len = ctx->total_size - offset;
        if (len > ctx->chunk_size)
        {
            len = ctx->chunk_size;
        }

        chunk_t *chunk = chunk_create(len, seq_id++);
        assert(chunk != NULL);

        chunk->start_ns = telemetry_now_ns();

        memcpy(chunk->data, ctx->mapped_in + offset, len);
        chunk->size = len;
        assert_chunk_valid(chunk);

        if (!bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&chunk))
        {
            chunk_destroy(&chunk);
            break;
        }
        assert_single_ownership((const chunk_t *const *)&chunk);
        offset += len;
    }

    // Broadcast one EOF sentinel per worker for clean pipeline teardown.
    for (size_t i = 0; i < ctx->num_workers; ++i)
    {
        chunk_t *sentinel = chunk_create_sentinel(seq_id++);
        assert(sentinel != NULL);

        if (!bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&sentinel))
        {
            chunk_destroy(&sentinel);
            break;
        }
        assert_single_ownership((const chunk_t *const *)&sentinel);
    }

    return NULL;
}

// Writer thread routine committing chunks from q2 directly into mapped output offsets.
static void *mmap_writer_thread(void *arg)
{
    mmap_writer_ctx_t *ctx = (mmap_writer_ctx_t *)arg;
    assert(ctx != NULL && ctx->in_queue != NULL && ctx->num_workers > 0);

    size_t sentinels_received = 0;
    chunk_t *chunk = NULL;

    // Drain q2 until all worker sentinels are received.
    while (bounded_queue_pop(ctx->in_queue, (pipeline_block_t **)&chunk))
    {
        assert_chunk_valid(chunk);

        if (chunk->is_eof)
        {
            sentinels_received++;
            chunk_destroy(&chunk);
            assert_single_ownership((const chunk_t *const *)&chunk);
            if (sentinels_received == ctx->num_workers)
            {
                break;
            }
            continue;
        }

        mmap_apply_egress_delay(ctx->egress_delay_us);
        size_t write_offset = (size_t)chunk->seq_id * ctx->chunk_size;
        assert(write_offset + chunk->size <= ctx->total_size);
        memcpy(ctx->mapped_out + write_offset, chunk->data, chunk->size);
        if (ctx->latency_file != NULL)
        {
            if (telemetry_record_latency(ctx->latency_file, chunk->seq_id, chunk->start_ns) != 0)
            {
                ctx->latency_failed = true;
            }
        }
        chunk_destroy(&chunk);
        assert_single_ownership((const chunk_t *const *)&chunk);
    }

    return NULL;
}

// Drain remaining items and destroy bounded queue resources.
static void mmap_drain_and_destroy_queue(bounded_queue_t *q)
{
    chunk_t *chunk = NULL;
    bounded_queue_shutdown(q);
    while (bounded_queue_pop(q, (pipeline_block_t **)&chunk))
    {
        if (chunk)
        {
            chunk_destroy(&chunk);
        }
    }
    bounded_queue_destroy(q);
}

// Run the full mmap-backed pipeline and wire queue/process telemetry to CSV.
int run_mmap_pipeline(const char *input_path, const char *output_path, size_t num_workers, size_t queue_cap,
                      size_t chunk_size, const char *csv_path, unsigned long egress_delay_us, FILE *latency_file,
                      const char *trace_path)
{
    if (!input_path || strcmp(input_path, "-") == 0 || !output_path || strcmp(output_path, "-") == 0)
    {
        fprintf(stderr, "Error: mmap mode requires regular file paths for both -i and -o.\n");
        return 1;
    }

    int fd_in = open(input_path, O_RDONLY);
    if (fd_in < 0)
    {
        perror("mmap_pipeline: failed to open input file");
        return 1;
    }

    struct stat st_in;
    if (fstat(fd_in, &st_in) != 0 || !S_ISREG(st_in.st_mode))
    {
        fprintf(stderr, "Error: mmap input must be a regular seekable file.\n");
        close(fd_in);
        return 1;
    }

    int fd_out = open(output_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd_out < 0)
    {
        perror("mmap_pipeline: failed to open output file");
        close(fd_in);
        return 1;
    }

    size_t total_size = (size_t)st_in.st_size;
    uint8_t *mapped_in = NULL;
    uint8_t *mapped_out = NULL;

    // Map non-empty input and pre-sized output files into virtual memory.
    if (total_size > 0)
    {
        if (ftruncate(fd_out, st_in.st_size) != 0)
        {
            perror("mmap_pipeline: ftruncate failed");
            close(fd_in);
            close(fd_out);
            return 1;
        }

        void *in_ptr = mmap(NULL, total_size, PROT_READ, MAP_PRIVATE, fd_in, 0);
        if (in_ptr == MAP_FAILED)
        {
            perror("mmap_pipeline: input mmap failed");
            close(fd_in);
            close(fd_out);
            return 1;
        }
        mapped_in = (uint8_t *)in_ptr;

        void *out_ptr = mmap(NULL, total_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_out, 0);
        if (out_ptr == MAP_FAILED)
        {
            perror("mmap_pipeline: output mmap failed");
            munmap(mapped_in, total_size);
            close(fd_in);
            close(fd_out);
            return 1;
        }
        mapped_out = (uint8_t *)out_ptr;
    }

    bounded_queue_t q1;
    bounded_queue_t q2;
    if (bounded_queue_init(&q1, queue_cap) != 0)
    {
        fprintf(stderr, "Failed to initialize bounded queues\n");
        if (mapped_out)
            munmap(mapped_out, total_size);
        if (mapped_in)
            munmap(mapped_in, total_size);
        close(fd_in);
        close(fd_out);
        return 1;
    }
    if (bounded_queue_init(&q2, queue_cap) != 0)
    {
        fprintf(stderr, "Failed to initialize bounded queues\n");
        bounded_queue_destroy(&q1);
        if (mapped_out)
            munmap(mapped_out, total_size);
        if (mapped_in)
            munmap(mapped_in, total_size);
        close(fd_in);
        close(fd_out);
        return 1;
    }

    queue_trace_t trace;
    bool trace_active = false;
    bool trace_error = false;

    if (trace_path != NULL)
    {
        if (queue_trace_start(&trace, &q1, &q2, trace_path) == 0)
        {
            trace_active = true;
        }
        else
        {
            fprintf(stderr, "Failed to start queue tracing\n");
            trace_error = true;
        }
    }
    pthread_t *worker_tids = (pthread_t *)malloc(sizeof(pthread_t) * num_workers);
    worker_ctx_t *worker_contexts = (worker_ctx_t *)malloc(sizeof(worker_ctx_t) * num_workers);
    if (worker_tids == NULL || worker_contexts == NULL)
    {
        fprintf(stderr, "mmap_pipeline: failed to allocate worker structures\n");
        if (trace_active)
            queue_trace_stop(&trace);
        if (mapped_out)
            munmap(mapped_out, total_size);
        if (mapped_in)
            munmap(mapped_in, total_size);
        close(fd_in);
        close(fd_out);
        mmap_drain_and_destroy_queue(&q1);
        mmap_drain_and_destroy_queue(&q2);
        free(worker_tids);
        free(worker_contexts);
        return 1;
    }

    mmap_reader_ctx_t r_ctx = {.mapped_in = mapped_in,
                               .total_size = total_size,
                               .chunk_size = chunk_size,
                               .out_queue = &q1,
                               .num_workers = num_workers};
    pthread_t reader_tid;
    pthread_create(&reader_tid, NULL, mmap_reader_thread, &r_ctx);

    for (size_t i = 0; i < num_workers; ++i)
    {
        worker_contexts[i].in_queue = &q1;
        worker_contexts[i].out_queue = &q2;
        worker_contexts[i].transform = NULL;
        worker_contexts[i].worker_id = i;
        worker_contexts[i].num_workers = num_workers;
        worker_contexts[i].kill_after_chunks = 0;
        worker_contexts[i].aborted = 0;
        pthread_create(&worker_tids[i], NULL, worker_thread, &worker_contexts[i]);
    }

    mmap_writer_ctx_t w_ctx = {.mapped_out = mapped_out,
                               .total_size = total_size,
                               .chunk_size = chunk_size,
                               .in_queue = &q2,
                               .num_workers = num_workers,
                               .egress_delay_us = egress_delay_us,
                               .latency_file = latency_file,
                               .latency_failed = false};
    pthread_t writer_tid;
    pthread_create(&writer_tid, NULL, mmap_writer_thread, &w_ctx);

    pthread_join(reader_tid, NULL);
    for (size_t i = 0; i < num_workers; ++i)
    {
        pthread_join(worker_tids[i], NULL);
    }
    pthread_join(writer_tid, NULL);
    if (trace_active)
    {
        if (queue_trace_stop(&trace) != 0)
        {
            fprintf(stderr, "Failed to export queue trace\n");
            trace_error = true;
        }
    }
    // Flush dirty pages and release virtual memory mappings before telemetry collection.
    int msync_error = 0;
    if (mapped_out)
    {
        if (msync(mapped_out, total_size, MS_SYNC) != 0)
        {
            perror("mmap_pipeline: msync failed");
            msync_error = 1;
        }
        munmap(mapped_out, total_size);
    }
    if (mapped_in)
    {
        munmap(mapped_in, total_size);
    }
    close(fd_in);
    close(fd_out);

    // Collect queue and process telemetry and export to CSV if requested.
    queue_telemetry_t q1_stats;
    queue_telemetry_t q2_stats;
    int rc = (w_ctx.latency_failed || trace_error || msync_error) ? 1 : 0;
    if (!bounded_queue_get_telemetry(&q1, &q1_stats) || !bounded_queue_get_telemetry(&q2, &q2_stats))
    {
        fprintf(stderr, "Failed to collect queue telemetry\n");
        rc = 1;
    }
    else
    {
        process_telemetry_t process_stats;
        if (telemetry_collect_process(&process_stats) != 0)
        {
            fprintf(stderr, "Failed to collect process telemetry\n");
            rc = 1;
        }
        else
        {
            fprintf(stderr, "Peak RSS: %ld KiB\n", process_stats.max_rss_kb);
            fprintf(stderr, "Read characters: %llu bytes\n", (unsigned long long)process_stats.rchar);
            fprintf(stderr, "Write characters: %llu bytes\n", (unsigned long long)process_stats.wchar);
            fprintf(stderr, "Storage read: %llu bytes\n", (unsigned long long)process_stats.read_bytes);
            fprintf(stderr, "Storage write: %llu bytes\n", (unsigned long long)process_stats.write_bytes);
            if (csv_path != NULL)
            {
                if (telemetry_export_csv(csv_path, num_workers, chunk_size, &q1_stats, &q2_stats, &process_stats) != 0)
                {
                    fprintf(stderr, "Failed to export telemetry CSV\n");
                    rc = 1;
                }
            }
        }
    }

    mmap_drain_and_destroy_queue(&q1);
    mmap_drain_and_destroy_queue(&q2);
    free(worker_tids);
    free(worker_contexts);

    return rc;
}
