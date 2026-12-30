/* Splits an http:// URL and chooses where its content is cached. */
#ifndef URL_H
#define URL_H

#include "http.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define URL_MAX_PATH 2048

typedef struct url {
    char host[HTTP_MAX_HOST];
    uint16_t port;
    char path[URL_MAX_PATH]; /* path and query, always starting with '/' */
} url;

/* Accepts only http:// URLs. A fragment ("#part") is dropped. */
bool url_parse(const char *text, url *result);

/* Writes "host/path", or "host:port/path" when the port is not 80. A host name
 * cannot contain ':', so two servers never share a folder. A path ending in
 * '/' becomes ".../index.html". Returns false when the name is too long or a
 * "." or ".." segment could leave the cache folder. */
bool url_cache_path(const url *address, char *output, size_t capacity);

#endif
