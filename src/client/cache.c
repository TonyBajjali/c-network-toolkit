#include "cache.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int open_part(int folder, const char *part, size_t length, bool create)
{
    char name[NAME_MAX + 1];

    if (length >= sizeof name) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(name, part, length);
    name[length] = '\0';
    if (create && mkdirat(folder, name, 0755) != 0 && errno != EEXIST)
        return -1;
    return openat(folder, name,
                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

int cache_open_folder(const char *root, const char *path, bool create,
                      const char **name)
{
    if (create && mkdir(root, 0755) != 0 && errno != EEXIST)
        return -1;

    int folder = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    while (folder >= 0) {
        path += strspn(path, "/");
        size_t length = strcspn(path, "/");
        if (path[length] == '\0')
            break;

        int next = open_part(folder, path, length, create);
        int saved = errno;
        close(folder);
        errno = saved;
        folder = next;
        path += length;
    }
    *name = path;
    return folder;
}

int cache_open_file(int folder, const char *name)
{
    struct stat info;
    /* O_NONBLOCK keeps open() from waiting if the name is a named pipe. */
    int file =
        openat(folder, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

    if (file >= 0 && (fstat(file, &info) != 0 || !S_ISREG(info.st_mode))) {
        close(file);
        return -1;
    }
    return file;
}

int cache_create_temporary(int folder, char temporary[32])
{
    int file = -1;

    /* O_EXCL never opens an existing file or link, so a leftover file only
     * means that the next number is tried. */
    errno = EEXIST;
    for (int i = 0; file < 0 && errno == EEXIST && i < 1000; i++) {
        snprintf(temporary, 32, ".part-%ld-%d", (long)getpid(), i);
        file = openat(folder, temporary,
                      O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    }
    return file;
}
