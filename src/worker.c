#define _POSIX_C_SOURCE 200809L

#include "common.h"
#include "bounded_queue.h"
#include "worker.h"
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <stdio.h>

static volatile sig_atomic_t sigusr1_triggered = 0;

static void sigusr1_handler(int sig)
{
    (void)sig;
    sigusr1_triggered = 1;
}

void worker_install_sigusr1_handler(void)
{
    struct sigaction sa;
    sa.sa_handler = sigusr1_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGUSR1, &sa, NULL) != 0)
    {
        perror("sigaction");
    }
}

static void default_transform(chunk_t *chunk)
{
    assert_chunk_valid(chunk);
}

void *worker_thread(void *arg)
{
    worker_ctx_t *ctx = (worker_ctx_t *)arg;
    assert(ctx != NULL && ctx->in_queue != NULL && ctx->out_queue != NULL);

    chunk_t *chunk = NULL;
    size_t processed = 0;

    while (bounded_queue_pop(ctx->in_queue, (pipeline_block_t **)&chunk))
    {
        assert_chunk_valid(chunk);

        if (chunk->is_eof)
        {
            if (!bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&chunk))
            {
                goto cleanup;
            }
            assert_single_ownership((const chunk_t *const *)&chunk);
            break;
        }

        if (ctx->transform)
        {
            ctx->transform(chunk);
        }
        else
        {
            default_transform(chunk);
        }

        assert_chunk_valid(chunk);

        if (!bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&chunk))
        {
            goto cleanup;
        }

        assert_single_ownership((const chunk_t *const *)&chunk);
        processed++;

        if (ctx->worker_id == 0 && ctx->kill_after_chunks > 0 && processed >= ctx->kill_after_chunks && !sigusr1_triggered)
        {
            pthread_kill(pthread_self(), SIGUSR1);
        }

        if (ctx->worker_id == 0 && sigusr1_triggered)
        {
            if (ctx->num_workers > 1)
            {
                chunk_t *sentinel = chunk_create_sentinel(UINT64_MAX);
                if (!sentinel || !bounded_queue_push(ctx->out_queue, (pipeline_block_t **)&sentinel))
                {
                    if (sentinel)
                    {
                        chunk_destroy(&sentinel);
                    }
                    ctx->aborted = 1;
                    goto cleanup;
                }
                assert_single_ownership((const chunk_t *const *)&sentinel);
                return NULL;
            }
            ctx->aborted = 1;
            goto cleanup;
        }
    }

    return NULL;

cleanup:
    bounded_queue_shutdown(ctx->in_queue);
    bounded_queue_shutdown(ctx->out_queue);
    if (chunk)
    {
        chunk_destroy(&chunk);
    }
    return NULL;
}

void *worker_routine(void *arg)
{
    return worker_thread(arg);
}
