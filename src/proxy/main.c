#include "filter.h"
#include "net.h"
#include "proxy.h"
#include "stop.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void print_usage(FILE *output)
{
    fputs("Usage: proxy [options] <filter-file>\n"
          "  -b ADDRESS   address to listen on (default 127.0.0.1)\n"
          "  -p PORT      port, 0 to choose a free one (default 8080)\n"
          "  -w WORKERS   worker threads, 1-256 (default 8)\n"
          "  -q LENGTH    waiting connections, 1-65535 (default 128)\n"
          "  -n REQUESTS  stop after this many connections (default: no limit)\n"
          "  -t SECONDS   network timeout, 1-3600 (default 15)\n"
          "  -h           show this help\n",
          output);
}

int main(int argc, char *argv[])
{
    proxy_options options = {.address = "127.0.0.1"};
    unsigned long port = 8080, workers = 8, queue = 128, limit = 0, seconds = 15;
    char error[512];
    int option;

    while ((option = getopt(argc, argv, "b:p:w:q:n:t:h")) != -1) {
        bool valid = true;
        switch (option) {
        case 'b':
            options.address = optarg;
            break;
        case 'p':
            valid = net_parse_number(optarg, 0, UINT16_MAX, &port);
            break;
        case 'w':
            valid = net_parse_number(optarg, 1, 256, &workers);
            break;
        case 'q':
            valid = net_parse_number(optarg, 1, UINT16_MAX, &queue);
            break;
        case 'n':
            valid = net_parse_number(optarg, 1, 1000000000, &limit);
            break;
        case 't':
            valid = net_parse_number(optarg, 1, 3600, &seconds);
            break;
        case 'h':
            print_usage(stdout);
            return EXIT_SUCCESS;
        default:
            print_usage(stderr);
            return 2;
        }
        if (!valid) {
            fprintf(stderr, "proxy: invalid value for -%c: %s\n", option, optarg);
            return 2;
        }
    }
    if (argc - optind != 1) {
        print_usage(stderr);
        return 2;
    }

    filter *rules = filter_load(argv[optind], error, sizeof error);
    if (rules == NULL) {
        fprintf(stderr, "proxy: %s\n", error);
        return EXIT_FAILURE;
    }
    options.port = (uint16_t)port;
    options.workers = workers;
    options.queue_limit = queue;
    options.max_requests = limit;
    options.timeout_ms = (int)seconds * 1000;
    options.rules = rules;

    int stop_fd = stop_on_signals();
    if (stop_fd < 0)
        perror("proxy: signals");
    int result = stop_fd < 0 ? -1 : proxy_run(&options, stop_fd);
    filter_destroy(rules);
    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
