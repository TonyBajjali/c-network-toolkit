#include "client.h"
#include "net.h"
#include "url.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void print_usage(FILE *output)
{
    fputs("Usage: http-client [options] <http://host[:port]/path>\n"
          "  -d FOLDER   cache folder (default \"cache\")\n"
          "  -t SECONDS  network timeout, 1-3600 (default 15)\n"
          "  -h          show this help\n",
          output);
}

int main(int argc, char *argv[])
{
    const char *cache_root = "cache";
    unsigned long seconds = 15;
    url address;
    int option;

    while ((option = getopt(argc, argv, "d:t:h")) != -1) {
        switch (option) {
        case 'd':
            cache_root = optarg;
            break;
        case 't':
            if (!net_parse_number(optarg, 1, 3600, &seconds)) {
                fprintf(stderr, "http-client: invalid timeout: %s\n", optarg);
                return 2;
            }
            break;
        case 'h':
            print_usage(stdout);
            return EXIT_SUCCESS;
        default:
            print_usage(stderr);
            return 2;
        }
    }
    if (argc - optind != 1 || *cache_root == '\0') {
        print_usage(stderr);
        return 2;
    }
    if (!url_parse(argv[optind], &address)) {
        fputs("http-client: not a valid http:// URL\n", stderr);
        return 2;
    }
    return client_get(&address, cache_root, (int)seconds * 1000) == 0
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
