#include "check.h"
#include "filter.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <unistd.h>

static bool blocks(const filter *rules, const char *address)
{
    struct in_addr parsed;

    inet_pton(AF_INET, address, &parsed);
    return filter_blocks_address(rules, parsed);
}

static void test_networks(void)
{
    static const struct {
        const char *rule, *inside, *outside;
    } cases[] = {
        {"10.0.0.0/8", "10.255.255.255", "11.0.0.0"},
        {"192.168.4.0/22", "192.168.7.255", "192.168.8.0"},
        {"172.16.0.0/12", "172.31.0.1", "172.32.0.1"},
        {"128.0.0.0/1", "255.255.255.255", "127.255.255.255"},
        {"203.0.113.6/31", "203.0.113.7", "203.0.113.8"},
        {"203.0.113.9/32", "203.0.113.9", "203.0.113.8"},
        {"203.0.113.9", "203.0.113.9", "203.0.113.10"},
        /* Bits after the prefix are ignored. */
        {"10.1.2.3/8", "10.9.9.9", "9.1.2.3"},
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        filter *rules = filter_create();
        CHECK(filter_add(rules, cases[i].rule));
        CHECK(blocks(rules, cases[i].inside));
        CHECK(!blocks(rules, cases[i].outside));
        filter_destroy(rules);
    }

    filter *everything = filter_create();
    CHECK(filter_add(everything, "0.0.0.0/0"));
    CHECK(blocks(everything, "0.0.0.0"));
    CHECK(blocks(everything, "255.255.255.255"));
    filter_destroy(everything);
}

static void test_hosts(void)
{
    filter *rules = filter_create();

    CHECK(filter_add(rules, "Blocked.Example"));
    CHECK(filter_add(rules, "3com.example."));
    CHECK(filter_blocks_host(rules, "blocked.example"));
    CHECK(filter_blocks_host(rules, "3com.example"));
    CHECK(!filter_blocks_host(rules, "blocked.example.org"));
    CHECK(!filter_blocks_host(rules, "www.blocked.example"));
    CHECK(!filter_blocks_host(rules, "blocked"));
    CHECK(!blocks(rules, "0.0.0.0"));
    filter_destroy(rules);
}

static void test_invalid_rules(void)
{
    static const char *const invalid[] = {
        "",           "10.0.0.0/33", "10.0.0.0/",    "10.0.0.0/-1", "10.0.0/8",
        "10.0.0.256", "1.2.3.4.5",   "10.0.0.0/8/8", "two words",   "host:80",
        "host/8",     "http://host", ".",
    };
    filter *rules = filter_create();

    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++)
        CHECK(!filter_add(rules, invalid[i]));
    filter_destroy(rules);
}

static filter *load_text(const char *text, char *error, size_t error_size)
{
    char path[] = "/tmp/filter-test-XXXXXX";
    int fd = mkstemp(path);

    CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    close(fd);
    filter *rules = filter_load(path, error, error_size);
    unlink(path);
    return rules;
}

static void test_files(void)
{
    char error[256] = "";

    filter *rules = load_text("# comment\r\n\r\n  one.example \r\n10.0.0.0/8",
                              error, sizeof error);
    CHECK(rules != NULL);
    if (rules != NULL) {
        CHECK(filter_blocks_host(rules, "one.example"));
        CHECK(blocks(rules, "10.1.1.1"));
    }
    filter_destroy(rules);

    rules = load_text("", error, sizeof error);
    CHECK(rules != NULL && !blocks(rules, "10.1.1.1"));
    filter_destroy(rules);

    CHECK(load_text("ok.example\n10.0.0.0/99\n", error, sizeof error) == NULL);
    CHECK(strstr(error, "line 2") != NULL);
    CHECK(filter_load("/nonexistent/filter", error, sizeof error) == NULL);
    CHECK(strstr(error, "cannot open") != NULL);
}

int main(void)
{
    test_networks();
    test_hosts();
    test_invalid_rules();
    test_files();
    return check_report("filter");
}
