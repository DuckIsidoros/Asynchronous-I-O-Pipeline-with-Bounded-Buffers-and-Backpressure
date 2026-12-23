#define _POSIX_C_SOURCE 200809L
#include "telemetry.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
int telemetry_collect_process(process_telemetry_t *stats)
{
    if (stats == NULL)
        return -1;

    memset(stats, 0, sizeof(*stats));

    /* Collect peak RSS */
    struct rusage usage;

    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return -1;

    stats->max_rss_kb = usage.ru_maxrss;
    /* Collect CPU execution time in microseconds */
    stats->user_cpu_us = (uint64_t)usage.ru_utime.tv_sec * 1000000ULL + (uint64_t)usage.ru_utime.tv_usec;

    stats->system_cpu_us = (uint64_t)usage.ru_stime.tv_sec * 1000000ULL + (uint64_t)usage.ru_stime.tv_usec;

    /* Collect context switch counters */
    stats->voluntary_ctx_switches = (uint64_t)usage.ru_nvcsw;

    stats->involuntary_ctx_switches = (uint64_t)usage.ru_nivcsw;
    /* Collect Linux process I/O counters */
    FILE *file = fopen("/proc/self/io", "r");

    if (file == NULL)
        return -1;

    char key[64];
    uint64_t value;
    unsigned int found = 0;

    while (fscanf(file, "%63s %" SCNu64, key, &value) == 2)
    {
        if (strcmp(key, "rchar:") == 0)
        {
            stats->rchar = value;
            found |= 1u;
        }
        else if (strcmp(key, "wchar:") == 0)
        {
            stats->wchar = value;
            found |= 2u;
        }
        else if (strcmp(key, "read_bytes:") == 0)
        {
            stats->read_bytes = value;
            found |= 4u;
        }
        else if (strcmp(key, "write_bytes:") == 0)
        {
            stats->write_bytes = value;
            found |= 8u;
        }
    }

    int close_result = fclose(file);

    if (close_result != 0 || found != 15u)
        return -1;

    return 0;
}

int telemetry_export_csv(const char *csv_path, size_t workers, size_t chunk_size, const queue_telemetry_t *q1,
                         const queue_telemetry_t *q2, const process_telemetry_t *process)
{
    if (!csv_path || !q1 || !q2 || !process)
        return -1;

    FILE *file = fopen(csv_path, "a+");
    if (!file)
        return -1;

    if (fseek(file, 0, SEEK_END) != 0)
    {
        fclose(file);
        return -1;
    }

    long file_size = ftell(file);
    if (file_size < 0)
    {
        fclose(file);
        return -1;
    }

    if (file_size == 0)
    {
        if (fprintf(file, "workers,queue_capacity,chunk_size,"
                          "q1_max_occupancy,q2_max_occupancy,"
                          "q1_producer_stall_ns,q1_consumer_stall_ns,"
                          "q2_producer_stall_ns,q2_consumer_stall_ns,"
                          "max_rss_kb,rchar,wchar,read_bytes,write_bytes,"
                          "user_cpu_us,system_cpu_us,"
                          "voluntary_ctx_switches,involuntary_ctx_switches\n") < 0)
        {
            fclose(file);
            return -1;
        }
    }

    int result = fprintf(file,
                         "%zu,%zu,%zu,%zu,%zu,"
                         "%llu,%llu,%llu,%llu,"
                         "%ld,%llu,%llu,%llu,%llu,"
                         "%llu,%llu,%llu,%llu\n",
                         workers, q1->capacity, chunk_size, q1->max_occupancy, q2->max_occupancy,
                         (unsigned long long)q1->producer_stall_ns, (unsigned long long)q1->consumer_stall_ns,
                         (unsigned long long)q2->producer_stall_ns, (unsigned long long)q2->consumer_stall_ns,
                         process->max_rss_kb, (unsigned long long)process->rchar, (unsigned long long)process->wchar,
                         (unsigned long long)process->read_bytes, (unsigned long long)process->write_bytes,
                         (unsigned long long)process->user_cpu_us, (unsigned long long)process->system_cpu_us,
                         (unsigned long long)process->voluntary_ctx_switches,
                         (unsigned long long)process->involuntary_ctx_switches);

    int close_result = fclose(file);

    if (result < 0 || close_result != 0)
        return -1;

    return 0;
}
uint64_t telemetry_now_ns(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return 0;
    }

    return (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
}
int telemetry_record_latency(FILE *file, uint64_t seq_id, uint64_t start_ns)
{
    uint64_t end_ns = telemetry_now_ns();

    if (file == NULL || start_ns == 0 || end_ns < start_ns)
    {
        return -1;
    }

    uint64_t latency_ns = end_ns - start_ns;

    if (fprintf(file, "%" PRIu64 ",%" PRIu64 "\n", seq_id, latency_ns) < 0)
    {
        return -1;
    }

    return 0;
}
FILE *telemetry_open_latency_csv(const char *path)
{
    if (path == NULL)
        return NULL;

    FILE *file = fopen(path, "wx");

    if (file == NULL)
        return NULL;

    if (fprintf(file, "sequence_id,latency_ns\n") < 0)
    {
        fclose(file);
        return NULL;
    }

    return file;
}
