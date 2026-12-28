#ifndef HYDRA_DIFF_MODEL_H
#define HYDRA_DIFF_MODEL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* A unified diff as rows to show: files, their lines with the numbers they
 * have before and after, and which part of a changed line changed. Portable;
 * the text is the caller's git output, taken over whole. */

enum diff_kind {
    DIFF_CONTEXT, DIFF_ADDED, DIFF_REMOVED,
    DIFF_GAP,       /* unchanged lines left out: `before` counts them; the text is what they are in */
    DIFF_NOTICE     /* what git says instead of lines: a binary file, a rename, a mode */
};
struct diff_line {
    size_t text;            /* offset in diff.text */
    uint32_t length;
    uint32_t mark, marked;  /* the changed part of a changed line: offset and bytes; 0 bytes: all of it */
    int before, after;      /* line numbers; 0 where the line does not exist */
    uint32_t columns;       /* one more than the columns the text takes; 0 until it is drawn */
    unsigned char kind;
};
struct diff_file {
    const char *path;
    char status;            /* A, D, R or M */
    size_t first, count;    /* its rows in diff.lines */
    unsigned added, removed;
    unsigned changes;       /* runs of changed lines */
    uint64_t revision;      /* of its rows: other changes, other number */
};
struct diff {
    char *text;
    size_t length;
    struct diff_line *lines;
    size_t line_count, line_room;
    struct diff_file *files;
    size_t file_count, file_room;
    unsigned added, removed;
    char base[72], base_name[128], error[160];
    bool cut;               /* the patch was longer than Hydra passes on */
    unsigned left;          /* new files git refused to compare, and the first of them */
    char left_name[128];
};

/* Reads what `hydra tui --diff-data` prints (src/fleet/centre/diff.c). Takes over
 * text, a malloc'd buffer of length bytes and a terminator; it is freed when
 * NULL is returned, for text that is something else or for want of memory. */
struct diff *diff_parse(char *text, size_t length);
void diff_free(struct diff *diff);
/* The file a row belongs to; file_count when there is none. */
size_t diff_file_of(const struct diff *diff, size_t line);
bool diff_changed(const struct diff_line *line);
/* The first row of the change after (direction 1) or before (-1) the one at
 * `line`, in any file; `line` itself when there is none. */
size_t diff_change_step(const struct diff *diff, size_t line, int direction);
/* Which change of its file `line` is in or after, counted from 1; 0 before the first. */
unsigned diff_change_number(const struct diff *diff, size_t line);
/* The row of `path` whose line has this number on that side and reads as
 * text; when it moved, the nearest that reads the same. SIZE_MAX: none. */
size_t diff_locate(const struct diff *diff, const char *path, bool before, int number, const char *text);
#endif
