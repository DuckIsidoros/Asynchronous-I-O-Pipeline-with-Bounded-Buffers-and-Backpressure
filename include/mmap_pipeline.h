#ifndef MMAP_PIPELINE_H
#define MMAP_PIPELINE_H

#include <stddef.h>
#include <stdio.h>

// Execute the memory-mapped (mmap) secondary I/O pipeline and export telemetry CSV if requested.
int run_mmap_pipeline(const char *input_path, const char *output_path, size_t num_workers, size_t queue_cap,
                      size_t chunk_size, const char *csv_path, unsigned long egress_delay_us, FILE *latency_file,
                      const char *trace_path);

#endif
