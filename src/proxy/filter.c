#include "filter.h"

#include "http.h"
#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct rule {
    struct rule *next;
    bool is_network;
    uint32_t network; /* host byte order, already masked */
    uint32_t mask;
    char host[HTTP_MAX_HOST];
};

struct filter {
    struct rule *first;
};

filter *filter_create(void)
{
    return calloc(1, sizeof(filter));
}

void filter_destroy(filter *rules)
{
    if (rules == NULL)
        return;
    while (rules->first != NULL) {
        struct rule *next = rules->first->next;
        free(rules->first);
        rules->first = next;
    }
    free(rules);
}

/* Keeps the first prefix_length bits. Shifting a 32-bit value by 32 is
 * undefined in C, so /0 needs its own case. */
static uint32_t network_mask(unsigned long prefix_length)
{
    return prefix_length == 0 ? 0 : UINT32_MAX << (32 - prefix_length);
}

static bool parse_network(const char *text, struct rule *rule)
{
    char address[INET_ADDRSTRLEN];
    struct in_addr parsed;
    unsigned long prefix_length = 32;
    const char *slash = strchr(text, '/');
    size_t length = slash == NULL ? strlen(text) : (size_t)(slash - text);

    if (length >= sizeof address)
        return false;
    memcpy(address, text, length);
    address[length] = '\0';
    if (inet_pton(AF_INET, address, &parsed) != 1)
        return false;
    if (slash != NULL && !net_parse_number(slash + 1, 0, 32, &prefix_length))
        return false;

    rule->is_network = true;
    rule->mask = network_mask(prefix_length);
    rule->network = ntohl(parsed.s_addr) & rule->mask;
    return true;
}

static bool parse_host(const char *text, struct rule *rule)
{
    uint16_t port;

    return strchr(text, ':') == NULL &&
           http_parse_authority(text, strlen(text), rule->host, &port);
}

bool filter_add(filter *rules, const char *text)
{
    struct rule *rule = calloc(1, sizeof *rule);

    if (rule == NULL)
        return false;
    /* Text made only of digits, dots and a slash is meant as a network. */
    bool looks_numeric = strspn(text, "0123456789./") == strlen(text);
    if (looks_numeric ? !parse_network(text, rule) : !parse_host(text, rule)) {
        free(rule);
        return false;
    }
    rule->next = rules->first;
    rules->first = rule;
    return true;
}

static char *trim(char *line)
{
    size_t length;

    line += strspn(line, " \t");
    length = strlen(line);
    while (length > 0 && strchr(" \t\r\n", line[length - 1]) != NULL)
        line[--length] = '\0';
    return line;
}

filter *filter_load(const char *path, char *error, size_t error_size)
{
    FILE *file = fopen(path, "r");
    char *line = NULL;
    size_t capacity = 0, number = 0;
    bool valid = true;

    if (file == NULL) {
        snprintf(error, error_size, "cannot open %s: %s", path, strerror(errno));
        return NULL;
    }
    filter *rules = filter_create();
    if (rules == NULL) {
        snprintf(error, error_size, "out of memory");
        fclose(file);
        return NULL;
    }

    while (valid && getline(&line, &capacity, file) >= 0) {
        const char *rule = trim(line);
        number++;
        if (*rule != '\0' && *rule != '#' && !filter_add(rules, rule)) {
            snprintf(error, error_size, "%s, line %zu: invalid rule", path, number);
            valid = false;
        }
    }
    if (valid && ferror(file)) {
        snprintf(error, error_size, "cannot read %s", path);
        valid = false;
    }
    free(line);
    fclose(file);
    if (!valid) {
        filter_destroy(rules);
        return NULL;
    }
    return rules;
}

bool filter_blocks_host(const filter *rules, const char *host)
{
    for (const struct rule *rule = rules->first; rule != NULL; rule = rule->next) {
        if (!rule->is_network && strcmp(rule->host, host) == 0)
            return true;
    }
    return false;
}

bool filter_blocks_address(const filter *rules, struct in_addr address)
{
    uint32_t value = ntohl(address.s_addr);

    for (const struct rule *rule = rules->first; rule != NULL; rule = rule->next) {
        if (rule->is_network && (value & rule->mask) == rule->network)
            return true;
    }
    return false;
}
