/* HTTP/1.x request parsing, request rewriting and error pages. */
#ifndef HTTP_H
#define HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HTTP_MAX_HEAD 8192
#define HTTP_MAX_HOST 256
/* Room for a rewritten request: the original head plus the added headers. */
#define HTTP_MAX_FORWARD (HTTP_MAX_HEAD + 512)

typedef struct http_request {
    char target[HTTP_MAX_HEAD]; /* path and query, always starting with '/' */
    char host[HTTP_MAX_HOST];   /* lower case, without a trailing dot */
    uint16_t port;
    int minor_version; /* 0 or 1 */
} http_request;

/* Length of the request or response head including the blank line, or 0 when
 * the blank line has not arrived yet. */
size_t http_head_length(const char *data, size_t length);

/* Splits "host" or "host:port". The port defaults to 80. */
bool http_parse_authority(const char *text, size_t length,
                          char host[HTTP_MAX_HOST], uint16_t *port);

/* Reads a complete head. Returns 0 when the proxy can serve the request,
 * otherwise the HTTP status to answer with (400, 501 or 508). */
int http_parse_request(const char *head, size_t length, http_request *request);

/* Writes the request to send to the origin server: other headers are kept,
 * headers meant only for this connection are removed. head must already have
 * passed http_parse_request(). Returns the length, or 0 if it does not fit. */
size_t http_build_forward(const char *head, size_t length,
                          const http_request *request, char *output,
                          size_t capacity);

/* Writes a complete error response. Returns its length, 0 if it does not fit. */
size_t http_error_page(int status, char *output, size_t capacity);

#endif
