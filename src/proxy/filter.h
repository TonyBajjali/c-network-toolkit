/* The proxy's block list: host names and IPv4 networks. */
#ifndef FILTER_H
#define FILTER_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct filter filter;

filter *filter_create(void);
void filter_destroy(filter *rules);

/* Adds one rule: "example.com", "10.0.0.0/8" or "192.0.2.7".
 * Returns false when the rule is invalid or memory ran out. */
bool filter_add(filter *rules, const char *rule);

/* Reads one rule per line. Blank lines and lines starting with '#' are
 * skipped. On failure returns NULL and describes the problem in error. */
filter *filter_load(const char *path, char *error, size_t error_size);

/* host must be lower case without a trailing dot, as http.h produces it. */
bool filter_blocks_host(const filter *rules, const char *host);
bool filter_blocks_address(const filter *rules, struct in_addr address);

#endif
