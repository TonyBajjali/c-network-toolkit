#include "http.h"

#include "net.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* Identifies this proxy in the Via header, which also reveals loops. */
#define PROXY_NAME "cnt-proxy"

/* A piece of the received text. It is not zero-terminated. */
typedef struct span {
    const char *start;
    size_t length;
} span;

static bool span_equals(span text, const char *word)
{
    return text.length == strlen(word) &&
           strncasecmp(text.start, word, text.length) == 0;
}

static bool span_contains(span text, const char *word)
{
    size_t length = strlen(word);

    for (size_t i = 0; i + length <= text.length; i++) {
        if (strncasecmp(text.start + i, word, length) == 0)
            return true;
    }
    return false;
}

static span span_trim(span text)
{
    while (text.length > 0 && (*text.start == ' ' || *text.start == '\t')) {
        text.start++;
        text.length--;
    }
    while (text.length > 0 && (text.start[text.length - 1] == ' ' ||
                               text.start[text.length - 1] == '\t'))
        text.length--;
    return text;
}

static bool is_token(span text)
{
    if (text.length == 0)
        return false;
    for (size_t i = 0; i < text.length; i++) {
        unsigned char c = (unsigned char)text.start[i];
        if (c >= 0x80 || (!isalnum(c) && strchr("!#$%&'*+-.^_`|~", c) == NULL))
            return false;
    }
    return true;
}

/* Takes the next CRLF-terminated line. Control characters are refused. */
static bool next_line(const char **cursor, const char *end, span *line)
{
    const char *newline = memchr(*cursor, '\n', (size_t)(end - *cursor));

    if (newline == NULL || newline == *cursor || newline[-1] != '\r')
        return false;
    line->start = *cursor;
    line->length = (size_t)(newline - 1 - *cursor);
    *cursor = newline + 1;

    for (size_t i = 0; i < line->length; i++) {
        unsigned char c = (unsigned char)line->start[i];
        if ((c < 0x20 && c != '\t') || c == 0x7f)
            return false;
    }
    return true;
}

enum header_result { HEADER_OK, HEADER_END, HEADER_BAD };

static enum header_result next_header(const char **cursor, const char *end,
                                      span *name, span *value)
{
    span line;

    if (!next_line(cursor, end, &line))
        return HEADER_BAD;
    if (line.length == 0)
        return HEADER_END;

    const char *colon = memchr(line.start, ':', line.length);
    if (colon == NULL)
        return HEADER_BAD;
    name->start = line.start;
    name->length = (size_t)(colon - line.start);
    value->start = colon + 1;
    value->length = line.length - name->length - 1;
    *value = span_trim(*value);
    return is_token(*name) ? HEADER_OK : HEADER_BAD;
}

size_t http_head_length(const char *data, size_t length)
{
    for (size_t i = 3; i < length; i++) {
        if (data[i] == '\n' && memcmp(data + i - 3, "\r\n\r\n", 4) == 0)
            return i + 1;
    }
    return 0;
}

bool http_parse_authority(const char *text, size_t length,
                          char host[HTTP_MAX_HOST], uint16_t *port)
{
    const char *colon = memchr(text, ':', length);
    size_t host_length = colon == NULL ? length : (size_t)(colon - text);

    *port = 80;
    if (colon != NULL && host_length + 1 < length) {
        char digits[6];
        size_t digit_count = length - host_length - 1;
        unsigned long value;

        if (digit_count >= sizeof digits)
            return false;
        memcpy(digits, colon + 1, digit_count);
        digits[digit_count] = '\0';
        if (!net_parse_number(digits, 1, UINT16_MAX, &value))
            return false;
        *port = (uint16_t)value;
    }

    /* "example.com." and "example.com" are the same host. */
    if (host_length > 1 && text[host_length - 1] == '.')
        host_length--;
    if (host_length == 0 || host_length >= HTTP_MAX_HOST)
        return false;
    for (size_t i = 0; i < host_length; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 0x80 || (!isalnum(c) && c != '.' && c != '-' && c != '_'))
            return false;
        host[i] = (char)tolower(c);
    }
    host[host_length] = '\0';
    return true;
}

/* Splits "METHOD target HTTP/1.x", separated by exactly one space each. */
static bool parse_request_line(span line, span *method, span *target,
                               int *minor_version)
{
    const char *end = line.start + line.length;
    const char *first = memchr(line.start, ' ', line.length);
    if (first == NULL)
        return false;
    const char *second = memchr(first + 1, ' ', (size_t)(end - first - 1));
    if (second == NULL)
        return false;

    span version = {second + 1, (size_t)(end - second - 1)};
    method->start = line.start;
    method->length = (size_t)(first - line.start);
    target->start = first + 1;
    target->length = (size_t)(second - first - 1);

    if (memchr(line.start, '\t', line.length) != NULL)
        return false; /* some servers would treat it like a space */
    if (version.length != 8 || memcmp(version.start, "HTTP/1.", 7) != 0 ||
        (version.start[7] != '0' && version.start[7] != '1'))
        return false;
    *minor_version = version.start[7] - '0';
    return is_token(*method) && target->length > 0;
}

/* Browsers send a proxy the full URL ("GET http://host/path"). That host then
 * decides where the request goes, so it must also be the one that is filtered. */
static bool apply_target(span target, http_request *request)
{
    static const char scheme[] = "http://";
    size_t scheme_length = sizeof scheme - 1;
    size_t used = 0;

    if (target.length > scheme_length &&
        strncasecmp(target.start, scheme, scheme_length) == 0) {
        span authority;

        target.start += scheme_length;
        target.length -= scheme_length;
        authority.start = target.start;
        authority.length = 0;
        while (authority.length < target.length &&
               target.start[authority.length] != '/' &&
               target.start[authority.length] != '?')
            authority.length++;
        if (!http_parse_authority(authority.start, authority.length,
                                  request->host, &request->port))
            return false;
        target.start += authority.length;
        target.length -= authority.length;
        if (target.length == 0 || *target.start == '?')
            request->target[used++] = '/';
    } else if (*target.start != '/') {
        return false;
    }

    if (used + target.length >= sizeof request->target)
        return false;
    memcpy(request->target + used, target.start, target.length);
    request->target[used + target.length] = '\0';
    return true;
}

int http_parse_request(const char *head, size_t length, http_request *request)
{
    const char *cursor = head;
    const char *end = head + length;
    span line, method, target, name, value;
    enum header_result result;
    bool has_host = false, has_body = false, has_loop = false;

    if (!next_line(&cursor, end, &line) ||
        !parse_request_line(line, &method, &target, &request->minor_version))
        return 400;

    while ((result = next_header(&cursor, end, &name, &value)) == HEADER_OK) {
        if (span_equals(name, "Host")) {
            if (has_host || !http_parse_authority(value.start, value.length,
                                                  request->host, &request->port))
                return 400;
            has_host = true;
        } else if (span_equals(name, "Transfer-Encoding") ||
                   (span_equals(name, "Content-Length") &&
                    !span_equals(value, "0"))) {
            has_body = true;
        } else if (span_equals(name, "Via") && span_contains(value, PROXY_NAME)) {
            has_loop = true;
        }
    }
    if (result == HEADER_BAD || !has_host)
        return 400;
    if (method.length != 3 || memcmp(method.start, "GET", 3) != 0)
        return 501;
    if (has_body || !apply_target(target, request))
        return 400;
    return has_loop ? 508 : 0;
}

/* Bounded output buffer. After an overflow it stays failed. */
typedef struct writer {
    char *data;
    size_t capacity;
    size_t used;
    bool failed;
} writer;

static void write_bytes(writer *out, const char *data, size_t length)
{
    if (out->failed || length > out->capacity - out->used) {
        out->failed = true;
        return;
    }
    memcpy(out->data + out->used, data, length);
    out->used += length;
}

static void write_text(writer *out, const char *text)
{
    write_bytes(out, text, strlen(text));
}

/* True for headers that describe one connection and must not be passed on,
 * including those the client names in its own Connection header. */
static bool is_connection_header(span name, const char *headers, const char *end)
{
    static const char *const fixed[] = {
        "Connection", "Proxy-Connection", "Keep-Alive", "Proxy-Authorization",
        "TE",         "Trailer",          "Upgrade",
    };
    span other, value;

    for (size_t i = 0; i < sizeof fixed / sizeof fixed[0]; i++) {
        if (span_equals(name, fixed[i]))
            return true;
    }
    while (next_header(&headers, end, &other, &value) == HEADER_OK) {
        if (!span_equals(other, "Connection"))
            continue;
        while (value.length > 0) {
            const char *comma = memchr(value.start, ',', value.length);
            span item = value;
            if (comma != NULL)
                item.length = (size_t)(comma - value.start);
            size_t taken = item.length + (comma != NULL ? 1 : 0);
            item = span_trim(item);
            if (item.length == name.length &&
                strncasecmp(item.start, name.start, name.length) == 0)
                return true;
            value.start += taken;
            value.length -= taken;
        }
    }
    return false;
}

size_t http_build_forward(const char *head, size_t length,
                          const http_request *request, char *output,
                          size_t capacity)
{
    writer out = {output, capacity, 0, false};
    const char *cursor = head;
    const char *end = head + length;
    const char *version = request->minor_version == 1 ? "1.1" : "1.0";
    span line, name, value;

    if (!next_line(&cursor, end, &line))
        return 0;

    write_text(&out, "GET ");
    write_text(&out, request->target);
    write_text(&out, " HTTP/");
    write_text(&out, version);
    write_text(&out, "\r\nHost: ");
    write_text(&out, request->host);
    if (request->port != 80) {
        char port[8];
        snprintf(port, sizeof port, ":%u", (unsigned)request->port);
        write_text(&out, port);
    }
    write_text(&out, "\r\n");

    const char *headers = cursor;
    while (next_header(&cursor, end, &name, &value) == HEADER_OK) {
        if (span_equals(name, "Host") || is_connection_header(name, headers, end))
            continue;
        write_bytes(&out, name.start, name.length);
        write_text(&out, ": ");
        write_bytes(&out, value.start, value.length);
        write_text(&out, "\r\n");
    }

    write_text(&out, "Via: ");
    write_text(&out, version);
    write_text(&out, " " PROXY_NAME "\r\nConnection: close\r\n\r\n");
    return out.failed ? 0 : out.used;
}

static const char *status_text(int status, const char **detail)
{
    switch (status) {
    case 400:
        *detail = "The request is not valid HTTP.";
        return "Bad Request";
    case 403:
        *detail = "The proxy filter blocks this address.";
        return "Forbidden";
    case 404:
        *detail = "The host name could not be found.";
        return "Not Found";
    case 408:
        *detail = "The request took too long to arrive.";
        return "Request Timeout";
    case 431:
        *detail = "The request headers are too large.";
        return "Request Header Fields Too Large";
    case 501:
        *detail = "Only the GET method is supported.";
        return "Not Implemented";
    case 503:
        *detail = "The proxy is busy. Try again later.";
        return "Service Unavailable";
    case 504:
        *detail = "The server did not answer in time.";
        return "Gateway Timeout";
    case 508:
        *detail = "The request already passed through this proxy.";
        return "Loop Detected";
    default:
        *detail = "The server could not be reached.";
        return "Internal Server Error";
    }
}

size_t http_error_page(int status, char *output, size_t capacity)
{
    const char *detail;
    const char *text = status_text(status, &detail);
    char body[512], date[64];
    time_t now = time(NULL);
    struct tm utc;

    gmtime_r(&now, &utc);
    strftime(date, sizeof date, "%a, %d %b %Y %H:%M:%S GMT", &utc);

    int body_length = snprintf(body, sizeof body,
                               "<!DOCTYPE html>\n<html><head><title>%d %s"
                               "</title></head>\n<body><h1>%d %s</h1>\n"
                               "<p>%s</p>\n</body></html>\n",
                               status, text, status, text, detail);
    int total = snprintf(output, capacity,
                         "HTTP/1.1 %d %s\r\nDate: %s\r\n"
                         "Content-Type: text/html; charset=utf-8\r\n"
                         "Content-Length: %d\r\nConnection: close\r\n\r\n%s",
                         status, text, date, body_length, body);
    return total < 0 || (size_t)total >= capacity ? 0 : (size_t)total;
}
