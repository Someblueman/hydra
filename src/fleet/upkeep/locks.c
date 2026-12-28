#define _XOPEN_SOURCE 700
#include "fleet/upkeep/upkeep.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

typedef bool (*lock_test)(const char *path);
static bool ownerless(const char *path) {
    char pid[F_PATH]; struct stat info, owner;
    if (stat(path, &info) || time(NULL) - info.st_mtime <= 60) return false;
    return !f_path(pid, sizeof(pid), path, "pid") && (stat(pid, &owner) || !owner.st_size);
}
/* Leaves the paths that pass in the list. */
static bool locks_where(struct f_names *paths, lock_test test) {
    char directory[F_PATH], path[F_PATH]; size_t kept = 0;
    *paths = (struct f_names){0};
    if (f_path(directory, sizeof(directory), f_home, "locks") || !f_names_load(paths, directory, "")) return false;
    for (size_t i = 0; i < paths->count; i++) {
        char *name = paths->names[i], *whole = NULL; const size_t length = strlen(name);
        const bool lock = length > 5 && !strcmp(name + length - 5, ".lock") && f_record_directory(directory, name) && !f_path(path, sizeof(path), directory, name) && test(path);
        if (lock) whole = strdup(path);
        free(name);
        if (whole) paths->names[kept++] = whole;
    }
    paths->count = kept;
    return true;
}
bool locks_stale(struct f_names *paths) { return locks_where(paths, f_lock_stale); }
bool locks_ownerless(struct f_names *paths) { return locks_where(paths, ownerless); }
