#include "bounded_queue.h"
#include "common.h"
#include "mmap_pipeline.h"
#include "queue_trace.h"
#include "reader.h"
#include "sequential.h"
#include "telemetry.h"
#include "worker.h"
#include "writer.h"
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

static void print_usage(const char *prog_name)
{
    fprintf(stderr,
            "Usage: %s [-i input_file] [-o output_file] [-w workers] [-q queue_cap] [-b chunk_size] [-m csv_path] [-l "
            "latency_csv] [-t trace_csv] [-M] [-S] [-d delay_us] [-E] [-k chunks]\n",
            prog_name);
    fprintf(stderr, "  -i <path>   Input file path (defaults to stdin)\n");
    fprintf(stderr, "  -o <path>   Output file path (defaults to stdout)\n");
    fprintf(stderr, "  -w <num>    Number of worker threads (default: 4)\n");
    fprintf(stderr, "  -q <cap>    Bounded queue capacity (default: 16)\n");
    fprintf(stderr, "  -b <size>   Chunk buffer size in bytes (default: 65536)\n");
    fprintf(stderr, "  -m <path>   Export telemetry metrics to CSV file\n");
    fprintf(stderr, "  -M          Use memory-mapped (mmap) secondary I/O paradigm\n");
    fprintf(stderr, "  -S          Use sequential blocking baseline mode\n");
    fprintf(stderr, "  -d <us>     Synthetic egress delay per chunk in microseconds (default: 0)\n");
    fprintf(stderr, "  -E          Enable mock EINTR and short-write fault injection in Writer\n");
    fprintf(stderr, "  -k <n>      Trigger deterministic SIGUSR1 on worker 0 after n chunks (default: 0)\n");
    fprintf(stderr, "  -l <path>   Export per-block latency to CSV file\n");
    fprintf(stderr, "  -t <path>   Export queue occupancy trace to CSV\n");
}

static bool parse_nonneg_ulong(const char *arg, unsigned long *out)
{
    if (arg == NULL || !isdigit((unsigned char)arg[0]))
    {
        return false;
    }

    errno = 0;
    char *end = NULL;
    unsigned long val = strtoul(arg, &end, 10);
    if (errno == ERANGE || end == arg || *end != '\0')
    {
        return false;
    }

    *out = val;
    return true;
}

static bool parse_positive_size(const char *arg, size_t *out)
{
    unsigned long val = 0;
    if (!parse_nonneg_ulong(arg, &val) || val == 0 || (unsigned long)(size_t)val != val)
    {
        return false;
    }

    *out = (size_t)val;
    return true;
}

static void drain_and_destroy_queue(bounded_queue_t *q)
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

int main(int argc, char *argv[])
{
    const char *input_path = NULL;
    const char *output_path = NULL;
    const char *csv_path = NULL;
    const char *latency_path = NULL;
    const char *trace_path = NULL;
    bool use_mmap = false;
    bool use_sequential = false;
    bool mock_short_write = false;
    unsigned long egress_delay_us = 0;
    size_t kill_after_chunks = 0;
    size_t num_workers = 4;
    size_t queue_cap = 16;
    size_t chunk_size = 65536;

    int opt;
    while ((opt = getopt(argc, argv, "i:o:w:q:b:m:l:t:MSd:Ek:h")) != -1)
    {
        switch (opt)
        {
        case 'i':
            input_path = optarg;
            break;
        case 'o':
            output_path = optarg;
            break;
        case 'w':
            if (!parse_positive_size(optarg, &num_workers))
            {
                fprintf(stderr, "Error: invalid value for -w: '%s'\n", optarg);
                return 1;
            }
            break;
        case 'q':
            if (!parse_positive_size(optarg, &queue_cap))
            {
                fprintf(stderr, "Error: invalid value for -q: '%s'\n", optarg);
                return 1;
            }
            break;
        case 'b':
            if (!parse_positive_size(optarg, &chunk_size))
            {
                fprintf(stderr, "Error: invalid value for -b: '%s'\n", optarg);
                return 1;
            }
            break;
        case 'm':
            csv_path = optarg;
            break;
        case 'l':
            latency_path = optarg;
            break;
        case 't':
            trace_path = optarg;
            break;
        case 'M':
            use_mmap = true;
            break;
        case 'S':
            use_sequential = true;
            break;
        case 'd':
            if (!parse_nonneg_ulong(optarg, &egress_delay_us))
            {
                fprintf(stderr, "Error: invalid value for -d: '%s'\n", optarg);
                return 1;
            }
            break;
        case 'E':
            mock_short_write = true;
            break;
        case 'k':
        {
            unsigned long val = 0;
            if (!parse_nonneg_ulong(optarg, &val) || (unsigned long)(size_t)val != val)
            {
                fprintf(stderr, "Error: invalid value for -k: '%s'\n", optarg);
                return 1;
            }
            kill_after_chunks = (size_t)val;
            break;
        }
        case 'h':
        default:
            print_usage(argv[0]);
            return (opt == 'h') ? 0 : 1;
        }
    }

    if (num_workers == 0 || queue_cap == 0 || chunk_size == 0)
    {
        fprintf(stderr, "Error: workers, queue_cap, and chunk_size must all be positive.\n");
        return 1;
    }
    if (use_sequential && use_mmap)
    {
        fprintf(stderr, "Error: -S and -M cannot be used together.\n");
        return 1;
    }

    if (use_mmap && (mock_short_write || kill_after_chunks != 0))
    {
        fprintf(stderr, "Error: -E and -k are not supported in mmap mode.\n");
        return 1;
    }
    if (use_sequential && (mock_short_write || kill_after_chunks != 0))
    {
        fprintf(stderr, "Error: requested option is not supported "
                        "by sequential mode yet.\n");
        return 1;
    }
    if (trace_path != NULL && use_sequential)
    {
        fprintf(stderr, "Error: sequential mode does not use bounded queues.\n");
        return 1;
    }
    worker_install_sigusr1_handler();

    if (use_mmap)
    {
        FILE *latency_file = NULL;

        if (latency_path != NULL)
        {
            latency_file = telemetry_open_latency_csv(latency_path);

            if (latency_file == NULL)
            {
                perror("Failed to open latency CSV");
                return 1;
            }
        }

        int result = run_mmap_pipeline(input_path, output_path, num_workers, queue_cap, chunk_size, csv_path,
                                       egress_delay_us, latency_file, trace_path);

        if (latency_file != NULL)
        {
            if (fclose(latency_file) != 0)
            {
                fprintf(stderr, "Failed to close latency CSV\n");
                result = 1;
            }
        }

        return result;
    }

    int fd_in = STDIN_FILENO;
    if (input_path != NULL && strcmp(input_path, "-") != 0)
    {
        fd_in = open(input_path, O_RDONLY);
        if (fd_in < 0)
        {
            perror("Failed to open input file");
            return 1;
        }
    }

    int fd_out = STDOUT_FILENO;
    if (output_path != NULL && strcmp(output_path, "-") != 0)
    {
        fd_out = open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd_out < 0)
        {
            perror("Failed to open output file");
            if (fd_in != STDIN_FILENO)
            {
                close(fd_in);
            }
            return 1;
        }
    }
    if (use_sequential)
    {
        FILE *latency_file = NULL;

        if (latency_path != NULL)
        {
            latency_file = telemetry_open_latency_csv(latency_path);

            if (latency_file == NULL)
            {
                fprintf(stderr, "Failed to open latency CSV\n");

                if (fd_in != STDIN_FILENO)
                    close(fd_in);

                if (fd_out != STDOUT_FILENO)
                    close(fd_out);

                return 1;
            }
        }

        int result = run_sequential_pipeline(fd_in, fd_out, chunk_size, egress_delay_us, latency_file);

        if (result != 0)
        {
            perror("Sequential pipeline failed");
        }
        if (latency_file != NULL)
        {
            if (fclose(latency_file) != 0)
            {
                fprintf(stderr, "Failed to close latency CSV\n");
                result = -1;
            }
        }

        if (fd_in != STDIN_FILENO)
        {
            close(fd_in);
        }

        if (fd_out != STDOUT_FILENO)
        {
            if (close(fd_out) != 0)
            {
                perror("Failed to close output file");
                result = -1;
            }
        }

        if (result == 0)
        {
            process_telemetry_t process_stats;

            if (telemetry_collect_process(&process_stats) != 0)
            {
                fprintf(stderr, "Failed to collect sequential telemetry\n");
                return 1;
            }

            fprintf(stderr, "Peak RSS: %ld KiB\n", process_stats.max_rss_kb);

            if (csv_path != NULL)
            {
                queue_telemetry_t q1_stats = {0};
                queue_telemetry_t q2_stats = {0};

                if (telemetry_export_csv(csv_path, 0, chunk_size, &q1_stats, &q2_stats, &process_stats) != 0)
                {
                    fprintf(stderr, "Failed to export sequential telemetry CSV\n");
                    return 1;
                }
            }
        }
        return (result == 0) ? 0 : 1;
    }
    FILE *latency_file = NULL;

    if (latency_path != NULL)
    {
        latency_file = telemetry_open_latency_csv(latency_path);

        if (latency_file == NULL)
        {
            perror("Failed to open latency CSV");

            if (fd_in != STDIN_FILENO)
                close(fd_in);

            if (fd_out != STDOUT_FILENO)
                close(fd_out);

            return 1;
        }
    }
    bounded_queue_t q1;
    bounded_queue_t q2;
    if (bounded_queue_init(&q1, queue_cap) != 0)
    {
        fprintf(stderr, "Failed to initialize bounded queues\n");
        if (latency_file != NULL)
            fclose(latency_file);
        if (fd_in != STDIN_FILENO)
        {
            close(fd_in);
        }
        if (fd_out != STDOUT_FILENO)
        {
            close(fd_out);
        }
        return 1;
    }
    if (bounded_queue_init(&q2, queue_cap) != 0)
    {
        fprintf(stderr, "Failed to initialize bounded queues\n");
        bounded_queue_destroy(&q1);
        if (latency_file != NULL)
            fclose(latency_file);
        if (fd_in != STDIN_FILENO)
        {
            close(fd_in);
        }
        if (fd_out != STDOUT_FILENO)
        {
            close(fd_out);
        }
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
        fprintf(stderr, "Failed to allocate worker structures\n");
        if (trace_active)
            queue_trace_stop(&trace);
        if (latency_file != NULL)
            fclose(latency_file);
        if (fd_in != STDIN_FILENO)
            close(fd_in);
        if (fd_out != STDOUT_FILENO)
            close(fd_out);
        drain_and_destroy_queue(&q1);
        drain_and_destroy_queue(&q2);
        free(worker_tids);
        free(worker_contexts);
        return 1;
    }

    reader_ctx_t r_ctx = {
        .fd_in = fd_in, .chunk_size = chunk_size, .out_queue = &q1, .num_workers = num_workers, .read_failed = 0};
    pthread_t reader_tid;
    pthread_create(&reader_tid, NULL, reader_thread, &r_ctx);

    for (size_t i = 0; i < num_workers; ++i)
    {
        worker_contexts[i].in_queue = &q1;
        worker_contexts[i].out_queue = &q2;
        worker_contexts[i].transform = NULL;
        worker_contexts[i].worker_id = i;
        worker_contexts[i].num_workers = num_workers;
        worker_contexts[i].kill_after_chunks = kill_after_chunks;
        worker_contexts[i].aborted = 0;
        pthread_create(&worker_tids[i], NULL, worker_thread, &worker_contexts[i]);
    }

    writer_ctx_t w_ctx = {.fd_out = fd_out,
                          .in_queue = &q2,
                          .num_workers = num_workers,
                          .egress_delay_us = egress_delay_us,
                          .mock_short_write = mock_short_write,
                          .latency_file = latency_file,
                          .latency_failed = false,
                          .write_failed = 0};
    pthread_t writer_tid;
    pthread_create(&writer_tid, NULL, writer_thread, &w_ctx);

    pthread_join(reader_tid, NULL);

    bool worker_aborted = false;
    for (size_t i = 0; i < num_workers; ++i)
    {
        pthread_join(worker_tids[i], NULL);
        if (worker_contexts[i].aborted)
            worker_aborted = true;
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
    bool latency_error = w_ctx.latency_failed;

    if (latency_file != NULL)
    {
        if (fclose(latency_file) != 0)
            latency_error = true;
    }

    if (latency_error)
    {
        fprintf(stderr, "Failed to export latency CSV\n");
    }
    queue_telemetry_t q1_stats;
    queue_telemetry_t q2_stats;
    bool telemetry_error = false;
    if (!bounded_queue_get_telemetry(&q1, &q1_stats) || !bounded_queue_get_telemetry(&q2, &q2_stats))
    {
        fprintf(stderr, "Failed to collect queue telemetry\n");
        telemetry_error = true;
    }
    else
    {
        process_telemetry_t process_stats;

        if (telemetry_collect_process(&process_stats) != 0)
        {
            fprintf(stderr, "Failed to collect process telemetry\n");
            telemetry_error = true;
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
                    telemetry_error = true;
                }
            }
        }
    }

    if (fd_in != STDIN_FILENO)
    {
        close(fd_in);
    }
    if (fd_out != STDOUT_FILENO)
    {
        close(fd_out);
    }

    drain_and_destroy_queue(&q1);
    drain_and_destroy_queue(&q2);

    free(worker_tids);
    free(worker_contexts);

    bool read_error = (r_ctx.read_failed != 0);
    if (read_error)
    {
        fprintf(stderr, "Pipeline read failed\n");
    }
    bool write_error = (w_ctx.write_failed != 0);
    if (write_error)
    {
        fprintf(stderr, "Pipeline write failed\n");
    }
    if (worker_aborted)
    {
        fprintf(stderr, "Pipeline aborted by worker signal\n");
    }

    return (latency_error || trace_error || telemetry_error || read_error || write_error || worker_aborted) ? 1 : 0;
}
