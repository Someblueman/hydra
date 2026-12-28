#include "fleet/fleet.h"
#include "fleet/worktree/disk_usage.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The files with several names that were counted: an open hash table whose
 * size is a power of two. */
struct seen { struct link { dev_t device; ino_t inode; bool used; } *links; size_t count, room; };
/* path is the directory being read. */
struct walk { struct seen seen; char path[F_PATH]; unsigned long long blocks; time_t end; bool complete, stopped; };

static struct link *place(const struct seen *seen, dev_t device, ino_t inode) {
    size_t at = (size_t)(((uint64_t)inode ^ ((uint64_t)device << 32)) * 0x9E3779B97F4A7C15ULL >> 20) & (seen->room - 1);
    while (seen->links[at].used && (seen->links[at].inode != inode || seen->links[at].device != device)) at = (at + 1) & (seen->room - 1);
    return &seen->links[at];
}
static bool grow(struct seen *seen) {
    struct seen wider = {.room = seen->room ? seen->room * 2 : 256, .count = seen->count};
    if (!(wider.links = calloc(wider.room, sizeof(*wider.links)))) return false;
    for (size_t i = 0; i < seen->room; i++) if (seen->links[i].used) *place(&wider, seen->links[i].device, seen->links[i].inode) = seen->links[i];
    free(seen->links); *seen = wider;
    return true;
}
/* Whether this file was counted under another name; remembers it if not. */
static bool counted(struct walk *walk, const struct stat *info) {
    struct seen *seen = &walk->seen; struct link *link;
    if (S_ISDIR(info->st_mode) || info->st_nlink < 2) return false;
    if (seen->count * 2 >= seen->room && !grow(seen)) { walk->complete = false; return false; }
    link = place(seen, info->st_dev, info->st_ino);
    if (link->used) return true;
    *link = (struct link){info->st_dev, info->st_ino, true}; seen->count++;
    return false;
}
static void count(struct walk *walk, const struct stat *info) {
    if (!counted(walk, info)) walk->blocks += (unsigned long long)info->st_blocks;
}

/* The names of the directories in a directory, each with its NUL. */
struct inner { char *names; size_t length, room; };
static bool remember(struct inner *inner, const char *name) {
    size_t size = strlen(name) + 1;
    if (inner->room - inner->length < size) {
        size_t room = (inner->room + size) * 2; char *names = realloc(inner->names, room);
        if (!names) return false;
        inner->names = names; inner->room = room;
    }
    memcpy(inner->names + inner->length, name, size); inner->length += size;
    return true;
}
static void read_entry(struct walk *walk, int directory, const char *name, struct inner *inner) {
    struct stat info;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return;
    if (fstatat(directory, name, &info, AT_SYMLINK_NOFOLLOW)) { walk->complete = false; return; }
    count(walk, &info);
    if (S_ISDIR(info.st_mode) && !remember(inner, name)) walk->complete = false;
}
/* Counts what is in the directory. It is closed before the ones inside it are
 * opened, so the depth of a tree needs no more files. */
static void read_directory(struct walk *walk) {
    struct inner inner = {0}; size_t length = strlen(walk->path); DIR *directory; struct dirent *entry;
    if (f_stopped || (walk->end && time(NULL) >= walk->end)) { walk->stopped = true; return; }
    if (!(directory = opendir(walk->path))) { walk->complete = false; return; }
    while ((entry = readdir(directory))) read_entry(walk, dirfd(directory), entry->d_name, &inner);
    closedir(directory);
    for (size_t at = 0; at < inner.length && !walk->stopped; at += strlen(inner.names + at) + 1) {
        if (f_format(walk->path + length, sizeof(walk->path) - length, "/%s", inner.names + at)) walk->complete = false; else read_directory(walk);
        walk->path[length] = '\0';
    }
    free(inner.names);
}
bool disk_usage(const char *path, unsigned seconds, unsigned long long *kib) {
    struct walk walk = {.complete = true, .end = seconds ? time(NULL) + (time_t)seconds + 1 : 0}; struct stat info;
    if (lstat(path, &info)) { *kib = 0; return false; }
    count(&walk, &info);
    if (S_ISDIR(info.st_mode)) { if (f_copy(walk.path, sizeof(walk.path), path)) walk.complete = false; else read_directory(&walk); }
    free(walk.seen.links);
    *kib = (walk.blocks + 1) / 2;
    return walk.complete && !walk.stopped;
}
