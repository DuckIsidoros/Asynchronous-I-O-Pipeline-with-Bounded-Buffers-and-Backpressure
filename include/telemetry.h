#ifndef TELEMETRY_H
#define TELEMETRY_H
#include "bounded_queue.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef struct
{
    long max_rss_kb;
    uint64_t rchar;
    uint64_t wchar;
    uint64_t read_bytes;
    uint64_t write_bytes;

    uint64_t user_cpu_us;
    uint64_t system_cpu_us;
    uint64_t voluntary_ctx_switches;
    uint64_t involuntary_ctx_switches;
} process_telemetry_t;

int telemetry_collect_process(process_telemetry_t *stats);
int telemetry_export_csv(const char *csv_path, size_t workers, size_t chunk_size, const queue_telemetry_t *q1,
                         const queue_telemetry_t *q2, const process_telemetry_t *process);
uint64_t telemetry_now_ns(void);
int telemetry_record_latency(
    FILE *file,
    uint64_t seq_id,
    uint64_t start_ns
);
FILE *telemetry_open_latency_csv(const char *path);
#endif
