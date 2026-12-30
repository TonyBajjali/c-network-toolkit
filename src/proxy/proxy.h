/* A filtering HTTP proxy that hands each connection to a thread pool. */
#ifndef PROXY_H
#define PROXY_H

#include "filter.h"

#include <stddef.h>
#include <stdint.h>

typedef struct proxy_options {
    const char *address;
    uint16_t port; /* 0 lets the system choose */
    size_t workers;
    size_t queue_limit;         /* connections that may wait for a worker */
    unsigned long max_requests; /* 0 means run until stopped */
    int timeout_ms;
    const filter *rules; /* read-only while the proxy runs */
} proxy_options;

/* Runs until stop_fd becomes readable or max_requests connections have been
 * accepted, then finishes the accepted ones. Returns 0, or -1 on failure. */
int proxy_run(const proxy_options *options, int stop_fd);

#endif
