#ifndef HYDRA_TUI_STORE_INTERNAL_H
#define HYDRA_TUI_STORE_INTERNAL_H
#include "store.h"
#include <stdbool.h>
#include <sys/stat.h>
#include <time.h>

/* What the parts of the store reader share (store_rows.c, store_files.c,
 * store_reader.c and store_heads.c). */

/* The store half of the local head snapshot (store.h). Its rules were fixed,
 * field for field, against the shell reader it replaced (`hydra tui --data`,
 * since removed) and are pinned by the rows recorded from that reader
 * (tests/test_tui_store_rows.sh): what a missing file reads as, which
 * directory a branch name selects, how a record that does not split into its
 * columns is reported. Where the shell read a path built from an empty
 * variable, the same path is read here; the comments that say "as find
 * walks" or "as awk counts" name the rule a helper keeps. */

#define WALK_DEPTH 16

void store_path_join(char *out, size_t size, const char *a, const char *b);
void store_path_child(char *out, size_t size, const char *directory, const char *name);
bool store_is_directory(const char *path);
bool store_is_file(const char *path);
bool store_has_bytes(const char *path);
void store_first_line_at(const char *directory, const char *name, char *out, size_t size);
void store_make_safe(char *text);
void store_count_lines(const char *path, const char *needle, unsigned *lines, unsigned *matching);
unsigned store_lines_equal(const char *path, const char *text);
/* Every entry below a directory, parents before children, in the order the
 * directory lists them (the order find prints them). Symbolic links below it
 * are not followed. */
typedef void walk_fn(const char *path, const char *name, const struct stat *info, void *context);
void store_walk(const char *directory, bool recurse, walk_fn *visit, void *context);
void store_list(const char *directory, walk_fn *visit, void *context);
unsigned store_count_children(const char *directory, bool directories);
unsigned store_count_named(const char *directory, const char *name, const char *text);
void store_count_events(struct store_cache *cache, const char *path, unsigned *lines, unsigned *signals);
/* ---- one read of each record file ---------------------------------------- */

/* A head's record files are each read once per snapshot, by whichever of the
 * row, the head's binding and the malformed-state check asks first; the later
 * askers get the same text. Nothing is kept between snapshots: the store is
 * written by other processes, and a cache of it would need its own
 * invalidation. */
enum head_field { F_BRANCH, F_DESIRED, F_SESSION, F_PROFILE, F_GROUP, F_CREATED, F_DEPENDENCIES, F_PR, F_CURRENT,
                  F_HEAD_ID, F_COUNT };
enum instance_field { I_ID, I_SESSION, I_DECLARED, I_OBSERVED, I_CONFIDENCE, I_COUNT };
/* The first line of a file, or that it could not be read. */
struct cached_line { char state; char *text; }; /* state: 0 not read, 1 read, 2 unreadable */
/* A terminal-mode file as the checks over it need it. */
struct mode_file {
    bool read, regular, has_bytes, first_ok, interactive, headless;
    char first[STORE_TEXT];
};

struct head_files {
    struct cached_line line[F_COUNT];
    struct mode_file mode;
    struct cached_line instance_line[I_COUNT];
    struct mode_file instance_mode;
};

void store_files_clear(struct head_files *f);
bool store_head_line(struct head_files *f, const char *directory, enum head_field field, char *out, size_t size);
const struct mode_file *store_mode_at(struct mode_file *m, const char *directory);
bool store_instance_line(struct head_files *f, const char *directory, enum instance_field field, char *out, size_t size);
/* ---- the project and its head directories -------------------------------- */

struct reader {
    const struct store_location *where;
    struct store_cache *cache;
    char project[STORE_TEXT];        /* a valid project ID, or empty */
    char project_dir[STORE_PATH], heads_dir[STORE_PATH], queue_dir[STORE_PATH];
    /* head_* directories in glob order, and the branch each one records. */
    char **names, **branches;
    struct head_files *files; /* one per directory */
    size_t count;
};

#define NO_HEAD ((size_t)-1)

bool store_reader_list(struct reader *r);
void store_reader_free(struct reader *r);
void store_reader_locate(struct reader *r);
bool store_head_record(struct head_files *f, const char *directory, char *record, size_t size);
void store_head_read(const struct reader *r, const char *state_source, char *record, struct store_head *h);

#endif
