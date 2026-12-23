#ifndef QUEUE_TRACE_H
#define QUEUE_TRACE_H

#include "bounded_queue.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

typedef struct
{
    bounded_queue_t *q1;
    bounded_queue_t *q2;

    pthread_t thread;
    atomic_bool stop;

    FILE *file;
    uint64_t start_ns;

    int failed;

} queue_trace_t;

int queue_trace_start(queue_trace_t *trace, bounded_queue_t *q1, bounded_queue_t *q2, const char *csv_path);

int queue_trace_stop(queue_trace_t *trace);

#endif
