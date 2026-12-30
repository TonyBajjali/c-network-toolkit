/* File access that cannot leave the cache folder. */
#ifndef CACHE_H
#define CACHE_H

#include <stdbool.h>

/* Opens the folder below root that holds path and points *name at the last
 * part of path. Each folder is opened relative to the one before it, and
 * symbolic links below root are refused. With create, missing folders are
 * made. path must have no "." or ".." parts. Returns -1 with errno set. */
int cache_open_folder(const char *root, const char *path, bool create,
                      const char **name);

/* Opens a regular file for reading. Returns -1 for anything else. */
int cache_open_file(int folder, const char *name);

/* Creates a new, empty file and writes its name to temporary. */
int cache_create_temporary(int folder, char temporary[32]);

#endif
