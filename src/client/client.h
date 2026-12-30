/* Downloads a page once and serves it from disk afterwards. */
#ifndef CLIENT_H
#define CLIENT_H

#include "url.h"

/* Writes the content to standard output and messages to standard error.
 * Only complete 200 responses are cached. Returns 0 on success, -1 when the
 * page could not be fetched or the server did not answer with 200. */
int client_get(const url *address, const char *cache_root, int timeout_ms);

#endif
