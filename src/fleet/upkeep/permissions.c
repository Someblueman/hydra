#define _XOPEN_SOURCE 700
#include "fleet/upkeep/upkeep.h"
#include "fleet/support/files.h"
#include <ftw.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define OPEN_DIRECTORIES 16
#define SHOWN 10

/* What a walk found: entries that others can write to, the user's own files
 * and directories apart from the rest. nftw hands its visitor no context. */
struct writable { char *shown[SHOWN]; size_t count; };
static struct { bool repair; size_t repaired; struct writable own, other; } walk;

static void note(struct writable *list, const char *path) {
    if (list->count < SHOWN) list->shown[list->count] = strdup(path);
    list->count++;
}
static int visit(const char *path, const struct stat *info, int kind, struct FTW *where) {
    const bool own = info->st_uid == getuid() && (S_ISREG(info->st_mode) || S_ISDIR(info->st_mode));
    (void)where;
    if (kind == FTW_NS || S_ISLNK(info->st_mode) || !(info->st_mode & (S_IWGRP | S_IWOTH))) return 0;
    if (own && walk.repair && !chmod(path, info->st_mode & 07777 & ~(mode_t)(S_IWGRP | S_IWOTH))) walk.repaired++;
    else note(own ? &walk.own : &walk.other, path);
    return 0;
}
static void look(const char *root) {
    struct stat info;
    if (*root && !lstat(root, &info) && S_ISDIR(info.st_mode)) (void)nftw(root, visit, OPEN_DIRECTORIES, FTW_PHYS);
}
static void list(struct writable *writable) {
    for (size_t i = 0; i < writable->count && i < SHOWN; i++) {
        printf("         - %s\n", writable->shown[i] ? writable->shown[i] : "");
        free(writable->shown[i]);
    }
    if (writable->count > SHOWN) printf("         ... and %zu more\n", writable->count - SHOWN);
}
bool state_private(const char *repository, bool repair) {
    memset(&walk, 0, sizeof(walk));
    walk.repair = repair;
    look(f_home); look(repository);
    if (walk.repaired) say_ok("Removed group and other write from %zu Hydra state entries (chmod go-w)", walk.repaired);
    if (walk.own.count) {
        say_failure("Hydra state is group- or other-writable, so Hydra refuses it:");
        say_next("hydra doctor --fix-permissions   (chmod go-w on your own files and directories only)");
        list(&walk.own);
    }
    if (walk.other.count) {
        say_failure("Writable Hydra state that is not your own file or directory (left unchanged):");
        say_next("inspect these entries, then remove them or correct their owner and mode yourself");
        list(&walk.other);
    }
    if (!walk.own.count && !walk.other.count) say_ok("Hydra state is private (no group- or other-writable entries)");
    return !walk.own.count && !walk.other.count;
}
