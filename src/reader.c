#define _POSIX_C_SOURCE 200809L
#include "reader.h"
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <assert.h>
#include <time.h>
#include <telemetry.h>

static void reader_backoff_us(long us)
{
    struct timespec ts = {.tv_sec = 0, .tv_nsec = us * 1000L};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
    {
    }
}

// Reader thread entry point executing the raw ingestion and packaging loop.
void *reader_thread(void *arg)
{
    // Cast argument to reader context and validate parameters.
    reader_ctx_t *ctx = (reader_ctx_t *)arg;
    assert(ctx != NULL && ctx->out_queue != NULL && ctx->chunk_size > 0 && ctx->num_workers > 0);
    ctx->read_failed = 0;

    // Initialize sequence counter for strict total ordering.
    uint64_t seq_id = 0;

    // Loop reading input data blocks until EOF is encountered.
    while (1)
    {
        // Allocate next data chunk for ingestion.
        chunk_t *chunk = chunk_create(ctx->chunk_size, seq_id);
        assert(chunk != NULL);
        chunk->start_ns = telemetry_now_ns();
        // Track accumulated bytes read for this chunk.
        size_t bytes_read = 0;
        bool eof_encountered = false;

        // Execute robust read loop handling short reads, EINTR, and EAGAIN/EWOULDBLOCK (FR-4).
        while (bytes_read < ctx->chunk_size)
        {
            // Perform read system call on input descriptor.
            ssize_t n = read(ctx->fd_in, chunk->data + bytes_read, ctx->chunk_size - bytes_read);
            if (n > 0)
            {
                // Advance buffer offset by transferred byte count.
                bytes_read += (size_t)n;
            }
            else if (n == 0)
            {
                // Detect stream EOF cleanly.
                eof_encountered = true;
                break;
            }
            else
            {
                // Retry immediately on EINTR; back off briefly on temporary unavailability.
                if (errno == EINTR)
                {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                {
                    reader_backoff_us(100);
                    continue;
                }
                perror("reader_thread: read error");
                ctx->read_failed = 1;
                eof_encountered = true;
                break;
            }
        }

        // Push valid data chunk to queue or discard empty/failed buffer.
        if (bytes_read > 0 && !ctx->read_failed)
        {
            // Set valid payload size and advance sequence identifier.
            chunk->size = bytes_read;
            seq_id++;
            assert_chunk_valid(chunk);

            // Transfer ownership to downstream queue.
            if (!bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&chunk))
            {
                // Destroy chunk on rejected push during shutdown.
                chunk_destroy(&chunk);
                break;
            }

            // Assert that caller surrendered ownership (Inv4).
            assert_single_ownership((const chunk_t *const *)&chunk);
        }
        else
        {
            // Release unused empty chunk when EOF or fatal read error occurs.
            chunk_destroy(&chunk);
        }

        // Terminate read loop when input stream terminates.
        if (eof_encountered)
        {
            break;
        }
    }

    if (ctx->read_failed)
    {
        bounded_queue_shutdown(ctx->out_queue);
        return NULL;
    }

    // Propagate exactly num_workers EOF sentinels for worker shutdown (FR-1, FR-5).
    for (size_t i = 0; i < ctx->num_workers; ++i)
    {
        // Allocate EOF sentinel chunk carrying monotonic sequence id.
        chunk_t *sentinel = chunk_create_sentinel(seq_id++);
        assert(sentinel != NULL);

        // Push sentinel into queue to terminate one downstream worker.
        if (!bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&sentinel))
        {
            // Destroy sentinel if queue is shut down.
            chunk_destroy(&sentinel);
            break;
        }

        // Verify single ownership transfer of sentinel chunk.
        assert_single_ownership((const chunk_t *const *)&sentinel);
    }

    // Exit reader thread cleanly.
    return NULL;
}
