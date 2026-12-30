#include "url.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

bool url_parse(const char *text, url *result)
{
    static const char scheme[] = "http://";
    size_t used = 0;

    if (strncasecmp(text, scheme, sizeof scheme - 1) != 0)
        return false;
    text += sizeof scheme - 1;

    size_t authority_length = strcspn(text, "/?#");
    if (!http_parse_authority(text, authority_length, result->host, &result->port))
        return false;
    text += authority_length;

    size_t path_length = strcspn(text, "#");
    if (path_length == 0 || *text != '/')
        result->path[used++] = '/';
    if (used + path_length >= sizeof result->path)
        return false;
    for (size_t i = 0; i < path_length; i++) {
        /* Spaces and control characters would change the request itself. */
        if ((unsigned char)text[i] <= 0x20 || text[i] == 0x7f)
            return false;
        result->path[used++] = text[i];
    }
    result->path[used] = '\0';
    return true;
}

static bool has_dot_segment(const char *path)
{
    while (*path != '\0') {
        size_t length = strcspn(path, "/");
        if ((length == 1 && path[0] == '.') ||
            (length == 2 && path[0] == '.' && path[1] == '.'))
            return true;
        path += length;
        path += strspn(path, "/");
    }
    return false;
}

bool url_cache_path(const url *address, char *output, size_t capacity)
{
    char port[8] = "";
    size_t path_length = strlen(address->path);
    const char *index =
        address->path[path_length - 1] == '/' ? "index.html" : "";

    if (has_dot_segment(address->path) || strcmp(address->host, ".") == 0 ||
        strcmp(address->host, "..") == 0)
        return false;
    if (address->port != 80)
        snprintf(port, sizeof port, ":%u", (unsigned)address->port);

    int length = snprintf(output, capacity, "%s%s%s%s", address->host, port,
                          address->path, index);
    return length >= 0 && (size_t)length < capacity;
}
