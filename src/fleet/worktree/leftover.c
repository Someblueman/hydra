#define _XOPEN_SOURCE 700
#include "fleet/worktree/leftover.h"
#include "fleet/head/head.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include "fleet/worktree/disk_usage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

#define CACHE_SECONDS 300
#define CACHE_UNKNOWN_SECONDS 60
#define CACHE_MEASURED 3

/* --- what is one --- */

bool tree_holds_work(const char *tree) {
    static const char *const status[] = {"status", "--porcelain=v1", NULL};
    struct git git; struct hydra_text lines = {0}; char *unkept; bool dirty = true;
    if (!git_open(&git, tree, -1, status)) return true;
    dirty = fgetc(git.out) != EOF;
    if (git_close(&git) || dirty) return true;
    dirty = !tree_unkept(tree, &lines);
    unkept = hydra_text_take(&lines);
    dirty = dirty || !unkept || *unkept;
    free(unkept);
    return dirty;
}

/* Where the project's worktrees go, with a "/" at the end; its heads, and the
 * worktrees their records name, as they are written and without links. */
struct known { char root[F_PATH], heads[F_PATH]; char **paths; size_t count; };
static void known_free(struct known *known) {
    for (size_t i = 0; i < known->count; i++) free(known->paths[i]);
    free(known->paths);
}
static bool known_load(struct known *known) {
    char directory[F_PATH], project[64], head[F_PATH]; struct f_names names; bool good = true;
    *known = (struct known){0};
    if (!f_project_directory(directory, project) || !f_project_tree(project, "", known->root) || f_path(known->heads, F_PATH, directory, "heads")) return false;
    if (!f_names_load(&names, known->heads, "head_")) return false;
    known->paths = calloc(names.count * 2 + 1, sizeof(*known->paths));
    for (size_t i = 0; (good = good && known->paths) && i < names.count; i++) {
        char *path = f_path(head, sizeof(head), known->heads, names.names[i]) ? NULL : f_record_text(head, "worktree"), *real;
        if (!(good = path != NULL)) break;
        if (*path && (real = realpath(path, NULL))) known->paths[known->count++] = real;
        known->paths[known->count++] = path;
    }
    f_names_free(&names);
    return good;
}
static bool knows(const struct known *known, const char *path) {
    char *real = realpath(path, NULL); bool found = false;
    for (size_t i = 0; !found && i < known->count; i++) found = !strcmp(known->paths[i], path) || (real && !strcmp(known->paths[i], real));
    free(real);
    return found;
}
static bool is_leftover(const struct known *known, const char *path) {
    const size_t length = strlen(known->root); const char *name = path + length;
    return !strncmp(path, known->root, length) && !strncmp(name, "head_", 5) && f_id(name) && f_record_directory(path, ".") &&
        !f_record_directory(known->heads, name) && !knows(known, path);
}

/* --- the list --- */

static bool add(struct leftovers *left, const char *path, const char *branch) {
    struct leftover *rows = realloc(left->rows, (left->count + 1) * sizeof(*rows)), *row;
    if (!rows) return false;
    left->rows = rows; row = &rows[left->count++];
    *row = (struct leftover){.branch = strdup(branch), .path = strdup(path), .dirty = tree_holds_work(path)};
    return row->branch && row->path;
}
/* One worktree of the listing: its lines up to an empty one. */
struct listed { char *path, branch[F_PATH]; };
static bool add_listed(struct leftovers *left, const struct known *known, struct listed *listed) {
    bool good = !listed->path || !is_leftover(known, listed->path) || add(left, listed->path, *listed->branch ? listed->branch : "-");
    free(listed->path);
    *listed = (struct listed){0};
    return good;
}
static bool read_line(struct listed *listed, const char *line) {
    static const char tree[] = "worktree ", branch[] = "branch ", heads[] = "refs/heads/";
    if (!strncmp(line, tree, strlen(tree))) { free(listed->path); return (listed->path = strdup(line + strlen(tree))) != NULL; }
    if (strncmp(line, branch, strlen(branch))) return true;
    line += strlen(branch);
    return !f_copy(listed->branch, sizeof(listed->branch), strncmp(line, heads, strlen(heads)) ? line : line + strlen(heads));
}
bool leftovers_load(struct leftovers *left) {
    static const char *const list[] = {"worktree", "list", "--porcelain", NULL};
    struct known known; struct listed listed = {0}; struct git git; char *line = NULL; size_t size = 0; ssize_t length; bool good;
    *left = (struct leftovers){0};
    good = known_load(&known);
    if (good && (good = git_open(&git, NULL, -1, list))) {
        while (good && (length = getline(&line, &size, git.out)) > 0) {
            if (line[length - 1] == '\n') line[length - 1] = '\0';
            good = *line ? read_line(&listed, line) : add_listed(left, &known, &listed);
        }
        good = add_listed(left, &known, &listed) && good;
        good = !git_close(&git) && good;
    }
    free(line); known_free(&known);
    return good;
}
void leftovers_free(struct leftovers *left) {
    for (size_t i = 0; i < left->count; i++) { free(left->rows[i].branch); free(left->rows[i].path); }
    free(left->rows);
    *left = (struct leftovers){0};
}

/* --- sizes --- */

static unsigned size_seconds(void) {
    const char *text = getenv("HYDRA_WORKTREE_SIZE_TIMEOUT"); unsigned long seconds;
    if (!text || !*text || strspn(text, "0123456789") != strlen(text)) return 5;
    seconds = strtoul(text, NULL, 10);
    return !seconds ? 2 : seconds > 86400 ? 86400 : (unsigned)seconds;
}
void leftovers_measure(struct leftovers *left) {
    for (size_t i = 0; i < left->count && !f_stopped; i++) left->rows[i].sized = disk_usage(left->rows[i].path, size_seconds(), &left->rows[i].kib);
}
/* The file cache/worktree-size/<name of the directory>: when, KiB or
 * "unknown", and the path, between tabs. */
static bool cache_path(const struct leftover *row, char directory[F_PATH], const char **name) {
    *name = strrchr(row->path, '/') + 1;
    return !f_path(directory, F_PATH, f_home, "cache/worktree-size");
}
static bool cached(struct leftover *row) {
    char directory[F_PATH], *line, *kib, *path; const char *name; long long age; bool known = false;
    if (!cache_path(row, directory, &name) || !(line = f_read_line(directory, name, F_PATH + 64))) return false;
    if ((kib = strchr(line, '\t')) && (path = strchr(kib + 1, '\t'))) {
        *kib++ = '\0'; *path++ = '\0';
        row->sized = strcmp(kib, "unknown") != 0;
        row->kib = row->sized ? strtoull(kib, NULL, 10) : 0;
        age = (long long)time(NULL) - strtoll(line, NULL, 10);
        known = !strcmp(path, row->path) && age >= 0 && age < (row->sized ? CACHE_SECONDS : CACHE_UNKNOWN_SECONDS);
    }
    if (!known) row->sized = false;
    free(line);
    return known;
}
/* Only saves time: a size that cannot be saved is measured again. */
static void remember(const struct leftover *row) {
    char directory[F_PATH], path[F_PATH], line[F_PATH + 64], size[32] = "unknown"; const char *name;
    if (row->sized && f_format(size, sizeof(size), "%llu", row->kib)) return;
    if (!cache_path(row, directory, &name) || f_mkdirs(directory) || f_path(path, sizeof(path), directory, name)) return;
    if (!f_format(line, sizeof(line), "%lld\t%s\t%s\n", (long long)time(NULL), size, row->path)) (void)f_write(path, line, strlen(line), true);
}
void leftovers_measure_cached(struct leftovers *left) {
    size_t measured = 0;
    for (size_t i = 0; i < left->count && !f_stopped; i++) {
        struct leftover *row = &left->rows[i];
        if (cached(row) || measured++ >= CACHE_MEASURED) continue;
        row->sized = disk_usage(row->path, 1, &row->kib);
        remember(row);
    }
}

/* --- words --- */

static void size_words(unsigned long long kib, char text[32]) {
    static const char *const units[] = {"KiB", "MiB", "GiB", "TiB"}; double value = (double)kib; size_t unit = 0;
    while (value >= 1024 && unit < 3) { value /= 1024; unit++; }
    if (f_format(text, 32, unit ? "%.1f %s" : "%.0f %s", value, units[unit])) *text = '\0';
}
void leftover_size(const struct leftover *row, char text[32]) {
    if (row->sized) size_words(row->kib, text);
    else (void)f_copy(text, 32, "size unknown");
}
void leftover_print(const struct leftover *row, const char *before) {
    char size[32];
    leftover_size(row, size);
    printf("%s%s (%s); %s; %s uncommitted changes\n", before, strcmp(row->branch, "-") ? row->branch : "detached HEAD", row->path, size, row->dirty ? "has" : "no");
}
char *leftovers_summary(const struct leftovers *left) {
    struct hydra_text text = {0}; unsigned long long kib = 0; size_t clean = 0, known = 0, unknown; char size[32];
    for (size_t i = 0; i < left->count; i++) { clean += !left->rows[i].dirty; known += left->rows[i].sized; kib += left->rows[i].sized ? left->rows[i].kib : 0; }
    unknown = left->count - known;
    size_words(kib, size);
    hydra_text_format(&text, "%zu leftover worktree%s from removed tasks, %s%s", left->count, left->count == 1 ? "" : "s", known && unknown ? "at least " : "", known ? size : "size unknown");
    if (known && unknown) hydra_text_format(&text, " (%zu size%s unknown)", unknown, unknown == 1 ? "" : "s");
    if (clean) hydra_text_format(&text, "; no uncommitted changes in %zu", clean);
    if (clean < left->count) hydra_text_format(&text, "%s uncommitted changes in %zu", clean ? "," : ";", left->count - clean);
    return hydra_text_take(&text);
}
