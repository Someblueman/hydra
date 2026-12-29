#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "store_internal.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The files of the state store: whether they are there, their lines, and the
 * counts that are kept until a file changes. */

/* A path from a format; empty when it does not fit, so nothing is ever read
 * from a cut-off name. */
void store_path(char *out, size_t size, const char *format, ...) {
    va_list arguments;
    int length;
    va_start(arguments, format);
    length = vsnprintf(out, size, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= size) out[0] = '\0';
}

void store_path_join(char *out, size_t size, const char *a, const char *b) {
    store_path(out, size, "%s%s", a, b);
}

void store_path_child(char *out, size_t size, const char *directory, const char *name) {
    store_path(out, size, "%s/%s", directory, name);
}

bool store_is_directory(const char *path) {
    struct stat info;
    return path[0] && stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool store_is_file(const char *path) {
    struct stat info;
    return path[0] && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

bool store_has_bytes(const char *path) {
    struct stat info;
    return path[0] && stat(path, &info) == 0 && info.st_size > 0;
}

/* The first line of a file, as `sed -n 1p` hands it to a shell variable.
 * False when the file cannot be read; out is then empty. */
bool store_first_line(const char *path, char *out, size_t size) {
    char bytes[STORE_PATH];
    size_t used = 0, i;
    ssize_t length;
    int fd;
    out[0] = '\0';
    fd = path[0] ? open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    if (fd < 0) return false;
    do length = read(fd, bytes, sizeof(bytes)); while (length < 0 && errno == EINTR);
    close(fd);
    if (length < 0) return false;
    for (i = 0; i < (size_t)length && bytes[i] != '\n'; i++)
        if (bytes[i] && used + 1U < size) out[used++] = bytes[i];
    out[used] = '\0';
    return true;
}

void store_first_line_at(const char *directory, const char *name, char *out, size_t size) {
    char path[STORE_PATH];
    store_path_join(path, sizeof(path), directory, name);
    (void)store_first_line(path, out, size);
}

/* Tabs, carriage returns and newlines would break a row: they become spaces. */
void store_make_safe(char *text) {
    for (; *text; text++) if (*text == '\t' || *text == '\r' || *text == '\n') *text = ' ';
}

static bool line_contains(const char *line, size_t length, const char *needle) {
    size_t size = strlen(needle), at;
    for (at = 0; at + size <= length; at++) if (!memcmp(line + at, needle, size)) return true;
    return false;
}

/* Lines of a regular file as awk counts records, and how many of them
 * contain needle (when given). */
void store_count_lines(const char *path, const char *needle, unsigned *lines, unsigned *matching) {
    FILE *file;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    *lines = 0;
    if (matching) *matching = 0;
    if (!store_is_file(path) || !(file = fopen(path, "rb"))) return;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        (*lines)++;
        if (matching && line_contains(line, (size_t)length, needle)) (*matching)++;
    }
    free(line);
    fclose(file);
}

/* Lines of a file that are exactly text. */
unsigned store_lines_equal(const char *path, const char *text) {
    FILE *file = store_is_file(path) ? fopen(path, "rb") : NULL;
    char *line = NULL;
    size_t capacity = 0, size = strlen(text);
    ssize_t length;
    unsigned count = 0;
    if (!file) return 0;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        if (length > 0 && line[length - 1] == '\n') length--;
        if ((size_t)length == size && !memcmp(line, text, size)) count++;
    }
    free(line);
    fclose(file);
    return count;
}
static void walk_entries(const char *directory, int depth, bool recurse, walk_fn *visit, void *context) {
    DIR *stream = depth < WALK_DEPTH ? opendir(directory) : NULL;
    struct dirent *entry;
    if (!stream) return;
    while ((entry = readdir(stream)) != NULL) {
        char path[STORE_PATH];
        struct stat info;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        store_path_child(path, sizeof(path), directory, entry->d_name);
        if (!path[0] || lstat(path, &info) != 0) continue;
        visit(path, entry->d_name, &info, context);
        if (recurse && S_ISDIR(info.st_mode)) walk_entries(path, depth + 1, true, visit, context);
    }
    closedir(stream);
}

/* As find walks: a starting point that is a symbolic link is not entered. */
void store_walk(const char *directory, bool recurse, walk_fn *visit, void *context) {
    struct stat info;
    if (directory[0] && lstat(directory, &info) == 0 && S_ISDIR(info.st_mode)) walk_entries(directory, 0, recurse, visit, context);
}

/* As a shell glob lists a directory: through a symbolic link too. */
void store_list(const char *directory, walk_fn *visit, void *context) {
    if (store_is_directory(directory)) walk_entries(directory, 0, false, visit, context);
}

struct tally { const char *name, *text; unsigned count; bool directories; };

static void tally_kind(const char *path, const char *name, const struct stat *info, void *context) {
    struct tally *t = context;
    (void)path; (void)name;
    if (t->directories ? S_ISDIR(info->st_mode) : S_ISREG(info->st_mode)) t->count++;
}

static void tally_named(const char *path, const char *name, const struct stat *info, void *context) {
    struct tally *t = context;
    if (!S_ISREG(info->st_mode) || strcmp(name, t->name)) return;
    t->count += t->text ? store_lines_equal(path, t->text) : 1U;
}

/* Files, or directories, directly inside a directory. */
unsigned store_count_children(const char *directory, bool directories) {
    struct tally t = {NULL, NULL, 0, directories};
    store_walk(directory, false, tally_kind, &t);
    return t.count;
}

/* Regular files called name anywhere below a directory; with text, the lines
 * in them that are exactly text. */
unsigned store_count_named(const char *directory, const char *name, const char *text) {
    struct tally t = {name, text, 0, false};
    store_walk(directory, true, tally_named, &t);
    return t.count;
}

bool store_stamp(const char *path, struct store_stamp *stamp) {
    struct stat info;
    memset(stamp, 0, sizeof(*stamp));
    if (!path[0] || stat(path, &info) != 0) return false;
    stamp->device = info.st_dev; stamp->inode = info.st_ino; stamp->size = info.st_size;
    stamp->seconds = info.st_mtime;
#ifdef __APPLE__
    stamp->nanoseconds = info.st_mtimespec.tv_nsec;
#else
    stamp->nanoseconds = info.st_mtim.tv_nsec;
#endif
    return true;
}

bool store_stamp_equal(const struct store_stamp *a, const struct store_stamp *b) {
    return a->device == b->device && a->inode == b->inode && a->size == b->size &&
           a->seconds == b->seconds && a->nanoseconds == b->nanoseconds;
}

bool store_valid_id(const char *value) {
    static const char *const prefixes[] = {"project_", "head_", "instance_", "run_", "step_", "evt_", "claim_", "pack_"};
    const char *suffix = NULL;
    size_t i;
    for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]) && !suffix; i++)
        if (!strncmp(value, prefixes[i], strlen(prefixes[i]))) suffix = value + strlen(prefixes[i]);
    if (!suffix || !*suffix) return false;
    return strspn(suffix, "0123456789abcdef") == strlen(suffix);
}

/* ---- cached line counts ------------------------------------------------- */

static struct store_cache_entry *cache_entry(struct store_cache *cache, const char *path) {
    size_t i;
    for (i = 0; i < cache->count; i++) if (!strcmp(cache->entries[i].path, path)) return &cache->entries[i];
    if (cache->count == cache->capacity) {
        size_t next = cache->capacity ? cache->capacity * 2U : 32U;
        void *grown = realloc(cache->entries, next * sizeof(*cache->entries));
        if (!grown) return NULL;
        cache->entries = grown; cache->capacity = next;
    }
    memset(&cache->entries[cache->count], 0, sizeof(*cache->entries));
    cache->entries[cache->count].path = strdup(path);
    return cache->entries[cache->count].path ? &cache->entries[cache->count++] : NULL;
}

/* An event log is read again only after it changed. */
void store_count_events(struct store_cache *cache, const char *path, unsigned *lines, unsigned *signals) {
    struct store_stamp now;
    struct store_cache_entry *entry = cache && store_stamp(path, &now) ? cache_entry(cache, path) : NULL;
    if (!entry) { store_count_lines(path, "\"type\":\"signal.", lines, signals); return; }
    if (!store_stamp_equal(&now, &entry->stamp)) {
        store_count_lines(path, "\"type\":\"signal.", &entry->lines, &entry->matching);
        entry->stamp = now;
    }
    *lines = entry->lines; *signals = entry->matching;
}

void store_cache_free(struct store_cache *cache) {
    size_t i;
    for (i = 0; i < cache->count; i++) free(cache->entries[i].path);
    free(cache->entries);
    memset(cache, 0, sizeof(*cache));
}
