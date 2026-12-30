#include "check.h"
#include "http.h"

#include <stdlib.h>

static int parse(const char *text, http_request *request)
{
    return http_parse_request(text, strlen(text), request);
}

static void test_head_length(void)
{
    CHECK(http_head_length("", 0) == 0);
    CHECK(http_head_length("\r\n\r", 3) == 0);
    CHECK(http_head_length("\r\n\r\n", 4) == 4);
    CHECK(http_head_length("GET / HTTP/1.0\r\n\r\nbody", 22) == 18);
    CHECK(http_head_length("GET / HTTP/1.0\n\n", 16) == 0);
}

static void test_authority(void)
{
    char host[HTTP_MAX_HOST];
    uint16_t port;
    char long_name[HTTP_MAX_HOST + 1];
    static const char *const invalid[] = {
        "",         ":80",   "host:0", "host:65536", "host:80a",
        "host:+80", "ho st", "[::1]",  "user@host",  "host:000080",
    };

    CHECK(http_parse_authority("Example.COM.", 12, host, &port));
    CHECK_TEXT(host, "example.com");
    CHECK(port == 80);
    CHECK(http_parse_authority("localhost:65535", 15, host, &port));
    CHECK_TEXT(host, "localhost");
    CHECK(port == 65535);
    CHECK(http_parse_authority("host:", 5, host, &port) && port == 80);

    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++)
        CHECK(!http_parse_authority(invalid[i], strlen(invalid[i]), host, &port));

    memset(long_name, 'a', sizeof long_name);
    CHECK(http_parse_authority(long_name, HTTP_MAX_HOST - 1, host, &port));
    CHECK(!http_parse_authority(long_name, HTTP_MAX_HOST, host, &port));
}

static void test_valid_requests(void)
{
    http_request request;

    CHECK(parse("GET /a?b=c HTTP/1.1\r\nAccept: */*\r\nhost: Example.com:8080"
                "\r\n\r\n", &request) == 0);
    CHECK_TEXT(request.target, "/a?b=c");
    CHECK_TEXT(request.host, "example.com");
    CHECK(request.port == 8080);
    CHECK(request.minor_version == 1);

    /* The host in a full URL is the real destination. */
    CHECK(parse("GET HTTP://real.example:81/x HTTP/1.0\r\nHost: other.example"
                "\r\n\r\n", &request) == 0);
    CHECK_TEXT(request.host, "real.example");
    CHECK_TEXT(request.target, "/x");
    CHECK(request.port == 81);
    CHECK(request.minor_version == 0);

    CHECK(parse("GET http://a.example?q=1 HTTP/1.1\r\nHost: a.example\r\n\r\n",
                &request) == 0);
    CHECK_TEXT(request.target, "/?q=1");
    CHECK(parse("GET http://a.example HTTP/1.1\r\nHost: a.example\r\n\r\n",
                &request) == 0);
    CHECK_TEXT(request.target, "/");
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\nContent-Length: 0\r\n\r\n",
                &request) == 0);
}

static void test_refused_requests(void)
{
    static const struct {
        int status;
        const char *text;
    } cases[] = {
        {400, "\r\n\r\n"},
        {400, "GET /\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\n\r\n"},
        {400, "GET / HTTP/2.0\r\nHost: a\r\n\r\n"},
        {400, "GET / HTTP/1.10\r\nHost: a\r\n\r\n"},
        {400, "GET  / HTTP/1.1\r\nHost: a\r\n\r\n"},
        {400, "GET / x HTTP/1.1\r\nHost: a\r\n\r\n"},
        {400, "GET /\tx HTTP/1.1\r\nHost: a\r\n\r\n"},
        {400, "GET page HTTP/1.1\r\nHost: a\r\n\r\n"},
        {400, "GET ftp://a/ HTTP/1.1\r\nHost: a\r\n\r\n"},
        {400, "GET http:///x HTTP/1.1\r\nHost: a\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost:\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\nno colon\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\n folded: x\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\nName : x\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\nX: b\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\nX: a\rb\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\n"},
        {400, "GET / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"},
        {501, "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\n"},
        {501, "CONNECT a:443 HTTP/1.1\r\nHost: a:443\r\n\r\n"},
        {501, "get / HTTP/1.1\r\nHost: a\r\n\r\n"},
        {508, "GET / HTTP/1.1\r\nHost: a\r\nVia: 1.1 x, 1.1 CNT-proxy\r\n\r\n"},
    };
    http_request request;

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int status = parse(cases[i].text, &request);
        if (status != cases[i].status)
            fprintf(stderr, "case %zu gave %d\n", i, status);
        CHECK(status == cases[i].status);
    }
}

static void test_forwarded_request(void)
{
    static const char head[] =
        "GET http://site.example:8080/page HTTP/1.1\r\n"
        "Host: ignored.example\r\n"
        "Accept: text/html\r\n"
        "Connection: keep-alive, X-Private\r\n"
        "X-Private: 1\r\n"
        "Proxy-Connection: keep-alive\r\n"
        "Proxy-Authorization: Basic eA==\r\n"
        "Cookie: a=b\r\n\r\n";
    static const char expected[] =
        "GET /page HTTP/1.1\r\n"
        "Host: site.example:8080\r\n"
        "Accept: text/html\r\n"
        "Cookie: a=b\r\n"
        "Via: 1.1 cnt-proxy\r\n"
        "Connection: close\r\n\r\n";
    http_request request;
    char output[HTTP_MAX_FORWARD];

    CHECK(parse(head, &request) == 0);
    size_t length = http_build_forward(head, strlen(head), &request, output,
                                       sizeof output);
    CHECK(length == strlen(expected) && memcmp(output, expected, length) == 0);

    /* Every smaller buffer is refused instead of overflowing. */
    for (size_t capacity = 0; capacity < strlen(expected); capacity++) {
        char *exact = malloc(capacity + 1);
        CHECK(http_build_forward(head, strlen(head), &request, exact,
                                 capacity) == 0);
        free(exact);
    }
}

/* Damages a valid request in many fixed ways. The sanitizer builds report any
 * access outside the exactly sized buffer. */
static void test_damaged_requests(void)
{
    static const char original[] =
        "GET http://a.example:80/x?y HTTP/1.1\r\nHost: a.example\r\n"
        "Connection: close, X\r\nX: 1\r\nVia: 1.0 other\r\n\r\n";
    static const char alphabet[] = "\r\n :,./?%\0\t\x7f\xff" "Aa09-";
    size_t length = sizeof original - 1;
    unsigned int state = 20240101;
    static http_request request;
    static char output[HTTP_MAX_FORWARD];
    int accepted = 0;

    for (int round = 0; round < 50000; round++) {
        state = state * 1103515245u + 12345u;
        size_t used = round % 4 == 0 ? (state >> 8) % length + 1 : length;
        char *copy = malloc(used);
        memcpy(copy, original, used);
        for (int edit = 0; edit < 1 + round % 3; edit++) {
            state = state * 1103515245u + 12345u;
            size_t position = (state >> 8) % used;
            state = state * 1103515245u + 12345u;
            copy[position] = alphabet[(state >> 8) % (sizeof alphabet - 1)];
        }
        if (http_parse_request(copy, used, &request) == 0) {
            accepted++;
            if (http_build_forward(copy, used, &request, output,
                                   sizeof output) == 0)
                CHECK(!"an accepted request must fit");
        }
        free(copy);
    }
    CHECK(accepted > 0);
}

static void test_error_pages(void)
{
    static const int statuses[] = {400, 403, 404, 408, 431, 500, 501, 503, 504, 508};
    char page[1024], start[32];

    for (size_t i = 0; i < sizeof statuses / sizeof statuses[0]; i++) {
        size_t length = http_error_page(statuses[i], page, sizeof page);
        size_t head = http_head_length(page, length);
        const char *header = strstr(page, "Content-Length: ");

        snprintf(start, sizeof start, "HTTP/1.1 %d ", statuses[i]);
        CHECK(strncmp(page, start, strlen(start)) == 0);
        CHECK(head > 0 && header != NULL &&
              strtoul(header + 16, NULL, 10) == length - head);
    }
    CHECK(http_error_page(400, page, 50) == 0);
}

int main(void)
{
    test_head_length();
    test_authority();
    test_valid_requests();
    test_refused_requests();
    test_forwarded_request();
    test_damaged_requests();
    test_error_pages();
    return check_report("http");
}
