#ifndef SEQUENTIAL_H
#define SEQUENTIAL_H

#include <stddef.h>

int run_sequential_pipeline(
    int fd_in,
    int fd_out,
    size_t chunk_size,
    unsigned long egress_delay_us
);

#endif
