#define _POSIX_C_SOURCE 200809L

#include "queue_trace.h"
#include "telemetry.h"

#include <errno.h>
#include <inttypes.h>
#include <time.h>

static int record_snapshot(queue_trace_t *trace)
{
    queue_telemetry_t q1_stats;
    queue_telemetry_t q2_stats;

    if (!bounded_queue_get_telemetry(trace->q1, &q1_stats))
        return -1;

    if (!bounded_queue_get_telemetry(trace->q2, &q2_stats))
        return -1;

    uint64_t now = telemetry_now_ns();

    if (now == 0 || now < trace->start_ns)
        return -1;

    if (fprintf(trace->file, "%" PRIu64 ",%zu,%zu,%zu,%zu\n", now - trace->start_ns, q1_stats.current_occupancy,
                q2_stats.current_occupancy, q1_stats.capacity, q2_stats.capacity) < 0)
    {
        return -1;
    }

    return 0;
}

static void *monitor_thread(void *arg)
{
    queue_trace_t *trace = arg;

    while (!atomic_load(&trace->stop))
    {
        struct timespec interval = {.tv_sec = 0, .tv_nsec = 5000000L};

        while (nanosleep(&interval, &interval) != 0)
        {
            if (errno != EINTR)
            {
                trace->failed = 1;
                return NULL;
            }
        }

        if (atomic_load(&trace->stop))
            break;

        if (record_snapshot(trace) != 0)
        {
            trace->failed = 1;
            break;
        }
    }

    return NULL;
}

int queue_trace_start(queue_trace_t *trace, bounded_queue_t *q1, bounded_queue_t *q2, const char *csv_path)
{
    if (!trace || !q1 || !q2 || !csv_path)
        return -1;

    trace->q1 = q1;
    trace->q2 = q2;
    trace->failed = 0;

    atomic_init(&trace->stop, false);

    trace->start_ns = telemetry_now_ns();

    if (trace->start_ns == 0)
        return -1;

    trace->file = fopen(csv_path, "wx");

    if (!trace->file)
        return -1;

    if (fprintf(trace->file, "elapsed_ns,q1_occupancy,q2_occupancy,"
                             "q1_capacity,q2_capacity\n") < 0 ||
        record_snapshot(trace) != 0)
    {
        fclose(trace->file);
        return -1;
    }

    if (pthread_create(&trace->thread, NULL, monitor_thread, trace) != 0)
    {
        fclose(trace->file);
        return -1;
    }

    return 0;
}

int queue_trace_stop(queue_trace_t *trace)
{
    if (!trace || !trace->file)
        return -1;

    atomic_store(&trace->stop, true);

    if (pthread_join(trace->thread, NULL) != 0)
        return -1;

    int result = trace->failed ? -1 : 0;

    if (record_snapshot(trace) != 0)
        result = -1;

    if (fclose(trace->file) != 0)
        result = -1;

    trace->file = NULL;

    return result;
}
