#define _POSIX_C_SOURCE 200809L
#include "sequential.h"

#include <errno.h>
#include <stdlib.h>
#include "telemetry.h"
#include <time.h>
#include <unistd.h>
int run_sequential_pipeline(int fd_in, int fd_out, size_t chunk_size, unsigned long egress_delay_us, FILE *latency_file)
{
    if (chunk_size == 0)
    {
        errno = EINVAL;
        return -1;
    }

    unsigned char *buffer = malloc(chunk_size);

    if (buffer == NULL)
        return -1;

    int result = 0;
    uint64_t seq_id = 0;
    while (1)
    {
        uint64_t start_ns = telemetry_now_ns();
        size_t total_read = 0;

        /* Read one chunk or until EOF */
        while (total_read < chunk_size)
        {
            ssize_t n = read(fd_in, buffer + total_read, chunk_size - total_read);

            if (n == 0)
                break;

            if (n < 0)
            {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                {
                    struct timespec backoff = {.tv_sec = 0, .tv_nsec = 100000L};
                    while (nanosleep(&backoff, &backoff) == -1 && errno == EINTR)
                    {
                    }
                    continue;
                }

                result = -1;
                goto cleanup;
            }

            total_read += (size_t)n;
        }

        if (total_read == 0)
            break;
        /* Simulate a slow output sink */
        if (egress_delay_us > 0)
        {
            struct timespec delay = {.tv_sec = (time_t)(egress_delay_us / 1000000UL),
                                     .tv_nsec = (long)((egress_delay_us % 1000000UL) * 1000UL)};

            while (nanosleep(&delay, &delay) != 0)
            {
                if (errno != EINTR)
                {
                    result = -1;
                    goto cleanup;
                }
            }
        }
        /* Write the complete chunk */
        size_t total_written = 0;

        while (total_written < total_read)
        {
            ssize_t n = write(fd_out, buffer + total_written, total_read - total_written);

            if (n < 0)
            {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                {
                    struct timespec backoff = {.tv_sec = 0, .tv_nsec = 100000L};
                    while (nanosleep(&backoff, &backoff) == -1 && errno == EINTR)
                    {
                    }
                    continue;
                }

                result = -1;
                goto cleanup;
            }

            if (n == 0)
            {
                errno = EIO;
                result = -1;
                goto cleanup;
            }

            total_written += (size_t)n;
        }
        if (latency_file != NULL)
        {
            if (telemetry_record_latency(latency_file, seq_id, start_ns) != 0)
            {
                errno = EIO;
                result = -1;
                goto cleanup;
            }
        }

        seq_id++;
    }

cleanup:
    free(buffer);
    return result;
}
