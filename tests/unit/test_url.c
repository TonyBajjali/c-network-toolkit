#include "check.h"
#include "net.h"
#include "url.h"

static void test_numbers(void)
{
    unsigned long value = 7;

    CHECK(net_parse_number("0", 0, 10, &value) && value == 0);
    CHECK(net_parse_number("65535", 0, 65535, &value) && value == 65535);
    CHECK(!net_parse_number("65536", 0, 65535, &value));
    CHECK(!net_parse_number("", 0, 10, &value));
    CHECK(!net_parse_number("-1", 0, 10, &value));
    CHECK(!net_parse_number(" 1", 0, 10, &value));
    CHECK(!net_parse_number("1x", 0, 10, &value));
    CHECK(!net_parse_number("99999999999999999999999", 0, (unsigned long)-1,
                            &value));
    CHECK(value == 65535);
}

static void test_parse(void)
{
    url address;

    CHECK(url_parse("http://Example.com", &address));
    CHECK_TEXT(address.host, "example.com");
    CHECK_TEXT(address.path, "/");
    CHECK(address.port == 80);
    CHECK(url_parse("http://a:8080/x/y?z=1#part", &address));
    CHECK_TEXT(address.path, "/x/y?z=1");
    CHECK(address.port == 8080);
    CHECK(url_parse("http://a?q", &address));
    CHECK_TEXT(address.path, "/?q");

    CHECK(!url_parse("https://a/", &address));
    CHECK(!url_parse("a.example/", &address));
    CHECK(!url_parse("http://", &address));
    CHECK(!url_parse("http:///x", &address));
    CHECK(!url_parse("http://a:70000/", &address));
    CHECK(!url_parse("http://a/x y", &address));
    CHECK(!url_parse("http://a/x\r\nHeader: 1", &address));

    char longest[URL_MAX_PATH + 16] = "http://a/";
    memset(longest + 9, 'x', URL_MAX_PATH - 2);
    CHECK(url_parse(longest, &address));
    longest[strlen(longest)] = 'x';
    CHECK(!url_parse(longest, &address));
}

static bool cache_path(const char *text, char *output, size_t capacity)
{
    url address;

    return url_parse(text, &address) &&
           url_cache_path(&address, output, capacity);
}

static void test_cache_path(void)
{
    char path[128];

    CHECK(cache_path("http://a/", path, sizeof path));
    CHECK_TEXT(path, "a/index.html");
    CHECK(cache_path("http://a/dir/", path, sizeof path));
    CHECK_TEXT(path, "a/dir/index.html");
    CHECK(cache_path("http://a:81/dir/page.html", path, sizeof path));
    CHECK_TEXT(path, "a:81/dir/page.html");
    /* Two different servers never share a folder. */
    char other[128];
    CHECK(cache_path("http://a_81/dir/page.html", other, sizeof other));
    CHECK(strcmp(path, other) != 0);
    CHECK(cache_path("http://a/..hidden/x..", path, sizeof path));

    CHECK(!cache_path("http://a/../x", path, sizeof path));
    CHECK(!cache_path("http://a/x/..", path, sizeof path));
    CHECK(!cache_path("http://a/./x", path, sizeof path));
    CHECK(!cache_path("http://a//../x", path, sizeof path));
    CHECK(!cache_path("http://../x", path, sizeof path));
    CHECK(!cache_path("http://a/long", path, 6));
}

int main(void)
{
    test_numbers();
    test_parse();
    test_cache_path();
    return check_report("url");
}
