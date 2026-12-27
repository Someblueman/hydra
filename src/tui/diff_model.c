#include "diff_model.h"
#include <stdlib.h>
#include <string.h>
/* Parsing of git's unified diff: see diff_model.h. Inside a hunk the counts
 * of its header say which lines belong to it, so a removed line that reads
 * "-- x" is never taken for a file header. */

void diff_free(struct diff *d) {
    if (!d) return;
    free(d->text); free(d->lines); free(d->files);
    free(d);
}

bool diff_changed(const struct diff_line *line) { return line->kind == DIFF_ADDED || line->kind == DIFF_REMOVED; }

/* ---- reading ---------------------------------------------------------------- */

struct reader {
    struct diff *d;
    size_t at;                /* the next line of the text */
    int before, after;        /* the numbers of the next lines */
    int left_before, left_after;    /* what is left of the hunk */
    int seen;                 /* the old line the last hunk ended with */
    char *mode;               /* "new file mode 100644" or the like of the file being read */
    bool failed;
};

/* The next line, ended in place; NULL at the end. */
static char *next_line(struct reader *r, size_t *length) {
    char *line = r->d->text + r->at, *end;
    if (r->at >= r->d->length) return NULL;
    end = memchr(line, '\n', r->d->length - r->at);
    *length = end ? (size_t)(end - line) : r->d->length - r->at;
    r->at += *length + (end ? 1U : 0U);
    line[*length] = '\0';
    return line;
}

static struct diff_file *file_now(struct reader *r) {
    return r->d->file_count ? &r->d->files[r->d->file_count - 1U] : NULL;
}

static struct diff_line *line_add(struct reader *r, enum diff_kind kind, const char *text, size_t length) {
    struct diff *d = r->d;
    struct diff_line *line;
    if (!d->file_count) return NULL;
    if (d->line_count == d->line_room) {
        size_t room = d->line_room ? d->line_room * 2U : 256U;
        struct diff_line *grown = realloc(d->lines, room * sizeof(*grown));
        if (!grown) { r->failed = true; return NULL; }
        d->lines = grown; d->line_room = room;
    }
    line = &d->lines[d->line_count++];
    memset(line, 0, sizeof(*line));
    line->text = (size_t)(text - d->text); line->length = (uint32_t)length; line->kind = (unsigned char)kind;
    file_now(r)->count++;
    return line;
}

/* An empty file that is new or gone has no hunks, and git says no more than
 * its mode: the row that stands for it is written over that. */
static void file_end(struct reader *r) {
    const struct diff_file *f = file_now(r);
    if (f && !f->count && r->mode) {
        const char *text = f->status == 'A' ? "New empty file" : "Empty file, deleted";
        size_t length = strlen(text);
        memcpy(r->mode, text, length + 1U);
        (void)line_add(r, DIFF_NOTICE, r->mode, length);
    }
    r->mode = NULL;
}

/* One character of a name git wrote as a C string, after its backslash. */
static char escaped(char **at) {
    static const char names[] = "abtnvfr", values[] = "\a\b\t\n\v\f\r";
    const char *name = strchr(names, **at);
    int value = 0, digits;
    if (**at && name) { (*at)++; return values[name - names]; }
    if (**at < '0' || **at > '7') return *(*at)++;
    for (digits = 0; digits < 3 && **at >= '0' && **at <= '7'; digits++) value = value * 8 + *(*at)++ - '0';
    return (char)value;
}

/* A path of git's in place: one with control characters, quotes or
 * backslashes stands between quotes, any other ends with a tab when it has
 * blanks. */
static char *path_of(char *text) {
    char *in = text + 1, *out = text;
    if (*text != '"') { text[strcspn(text, "\t")] = '\0'; return text; }
    while (*in && *in != '"') {
        if (*in == '\\' && in[1]) { in++; *out++ = escaped(&in); }
        else *out++ = *in++;
    }
    *out = '\0';
    return text;
}

/* The path in "a/PATH" or "b/PATH"; NULL for anything else (/dev/null). */
static char *side_path(char *text, char side) {
    char *path = path_of(text);
    return path[0] == side && path[1] == '/' ? path + 2 : NULL;
}

/* "diff --git a/PATH b/PATH": the path until better lines name it. Both are
 * the same unless the file was renamed, which has lines of its own. */
static void file_add(struct reader *r, char *line, size_t length) {
    struct diff *d = r->d;
    struct diff_file *f;
    size_t prefix = strlen("diff --git a/");
    file_end(r);
    if (d->file_count == d->file_room) {
        size_t room = d->file_room ? d->file_room * 2U : 32U;
        struct diff_file *grown = realloc(d->files, room * sizeof(*grown));
        if (!grown) { r->failed = true; return; }
        d->files = grown; d->file_room = room;
    }
    f = &d->files[d->file_count++];
    memset(f, 0, sizeof(*f));
    f->status = 'M'; f->first = d->line_count;
    if (line[prefix - 2U] == '"') f->path = path_of(line + prefix - 2U) + 2;
    else f->path = length > prefix ? line + prefix + (length - prefix + 3U) / 2U : line;
    r->seen = 0; r->left_before = r->left_after = 0;
}

static bool starts(const char *line, const char *with) { return !strncmp(line, with, strlen(with)); }

/* "@@ -14,3 +14,8 @@ cmd_kill() {": the numbers, then what it is in. */
static void hunk(struct reader *r, char *line) {
    char *at = line + 4, *end;
    long before = strtol(at, &end, 10), before_count = 1, after, after_count = 1;
    int skipped;
    struct diff_line *gap;
    if (*end == ',') before_count = strtol(end + 1, &end, 10);
    at = strchr(end, '+');
    if (!at) return;
    after = strtol(at + 1, &end, 10);
    if (*end == ',') after_count = strtol(end + 1, &end, 10);
    at = strstr(end, "@@");
    at = at ? at + 2 : end;
    if (*at == ' ') at++;
    r->before = (int)before; r->after = (int)after;
    r->left_before = (int)before_count; r->left_after = (int)after_count;
    skipped = (int)before - r->seen - (before_count ? 1 : 0);
    if (skipped > 0 && (gap = line_add(r, DIFF_GAP, at, strlen(at))) != NULL) gap->before = skipped;
    r->seen = (int)before + (int)before_count - (before_count ? 1 : 0);
}

static void hunk_line(struct reader *r, const char *line, size_t length) {
    struct diff_file *f = file_now(r);
    enum diff_kind kind = *line == '+' ? DIFF_ADDED : *line == '-' ? DIFF_REMOVED : DIFF_CONTEXT;
    const struct diff_line *last = f->count ? &r->d->lines[r->d->line_count - 1U] : NULL;
    bool begins = kind != DIFF_CONTEXT && !(last && diff_changed(last));
    struct diff_line *added;
    if (*line == '\\') { (void)line_add(r, DIFF_NOTICE, line + 2, length > 2U ? length - 2U : 0U); return; }
    added = line_add(r, kind, length ? line + 1 : line, length ? length - 1U : 0U);
    if (!added) return;
    f->changes += begins;
    if (kind != DIFF_ADDED) { added->before = r->before++; r->left_before--; }
    if (kind != DIFF_REMOVED) { added->after = r->after++; r->left_after--; }
    f->added += kind == DIFF_ADDED; f->removed += kind == DIFF_REMOVED;
}

/* "--- a/PATH", "+++ b/PATH", "rename from PATH", "rename to PATH"; false
 * for a line that names nothing. */
static bool name_line(struct reader *r, char *line, size_t length) {
    struct diff_file *f = file_now(r);
    char *path = NULL;
    if (starts(line, "+++ ")) path = side_path(line + 4, 'b');
    else if (starts(line, "--- ")) path = f->status == 'D' ? side_path(line + 4, 'a') : NULL;
    else if (starts(line, "rename to ")) path = path_of(line + 10);
    else if (starts(line, "rename from ")) { f->status = 'R'; (void)line_add(r, DIFF_NOTICE, line, length); }
    else return false;
    if (path) f->path = path;
    return true;
}

/* The lines between a file's first and its hunks. */
static void header_line(struct reader *r, char *line, size_t length) {
    struct diff_file *f = file_now(r);
    if (name_line(r, line, length)) return;
    if (starts(line, "@@ -")) hunk(r, line);
    else if (starts(line, "new file mode ")) { f->status = 'A'; r->mode = line; }
    else if (starts(line, "deleted file mode ")) { f->status = 'D'; r->mode = line; }
    else if (starts(line, "Binary files ")) {
        static const char text[] = "Binary file";
        line[sizeof(text) - 1U] = '\0';
        (void)line_add(r, DIFF_NOTICE, line, sizeof(text) - 1U);
    } else if (starts(line, "old mode ") || starts(line, "new mode ")) (void)line_add(r, DIFF_NOTICE, line, length);
}

static void read_patch(struct reader *r) {
    size_t length;
    char *line;
    while (!r->failed && (line = next_line(r, &length)) != NULL) {
        bool inside = r->left_before > 0 || r->left_after > 0;
        if (r->d->file_count && (inside || *line == '\\')) hunk_line(r, line, length);
        else if (starts(line, "diff --git ")) file_add(r, line, length);
        else if (r->d->file_count) header_line(r, line, length);
    }
    if (!r->failed) file_end(r);
}

/* ---- the changed part of a line ---------------------------------------------- */

static bool character_start(const char *text, size_t at) { return ((unsigned char)text[at] & 0xc0U) != 0x80U; }

/* Marks what differs between a removed line and the one that replaced it,
 * when enough stayed the same for that to help. */
static void mark_pair(const struct diff *d, struct diff_line *old, struct diff_line *new) {
    const char *a = d->text + old->text, *b = d->text + new->text;
    size_t shorter = old->length < new->length ? old->length : new->length, longer = old->length + new->length - shorter;
    size_t head = 0, tail = 0, blanks = 0;
    while (head < shorter && a[head] == b[head]) head++;
    while (head && head < shorter && !character_start(a, head)) head--;
    while (tail < shorter - head && a[old->length - tail - 1U] == b[new->length - tail - 1U]) tail++;
    while (tail && !character_start(a, old->length - tail)) tail--;
    while (blanks < head && (a[blanks] == ' ' || a[blanks] == '\t')) blanks++;
    if ((head - blanks + tail) * 3U < longer - blanks) return;
    old->mark = new->mark = (uint32_t)head;
    old->marked = (uint32_t)(old->length - head - tail);
    new->marked = (uint32_t)(new->length - head - tail);
}

/* Removed lines and as many added right after them are taken for the same lines, changed. */
static void mark_changes(struct diff *d) {
    size_t i = 0, k, removed, added;
    if (!d->lines) return;
    while (i < d->line_count) {
        for (removed = 0; i + removed < d->line_count && d->lines[i + removed].kind == DIFF_REMOVED; removed++) {}
        for (added = 0; i + removed + added < d->line_count && d->lines[i + removed + added].kind == DIFF_ADDED; added++) {}
        if (removed == added) for (k = 0; k < removed; k++) mark_pair(d, &d->lines[i + k], &d->lines[i + removed + k]);
        i += removed + added ? removed + added : 1U;
    }
}

static uint64_t mix(uint64_t hash, const char *text, size_t length) {
    size_t i;
    for (i = 0; i < length; i++) hash = (hash ^ (unsigned char)text[i]) * UINT64_C(1099511628211);
    return hash;
}

static void sum_files(struct diff *d) {
    size_t i, k;
    for (i = 0; i < d->file_count; i++) {
        struct diff_file *f = &d->files[i];
        f->revision = UINT64_C(14695981039346656037);
        for (k = f->first; d->lines && k < f->first + f->count; k++) {
            const struct diff_line *line = &d->lines[k];
            char kind = (char)('0' + line->kind);
            if (line->kind == DIFF_GAP || line->kind == DIFF_CONTEXT) continue;
            f->revision = mix(mix(f->revision, &kind, 1U), d->text + line->text, line->length);
        }
        d->added += f->added; d->removed += f->removed;
    }
}

/* ---- the document ------------------------------------------------------------- */

static void copy_field(char *out, size_t size, const char *from, size_t length) {
    if (length >= size) length = size - 1U;
    memcpy(out, from, length);
    out[length] = '\0';
}

/* The rows before the patch; false when the text is not such a document. */
static bool read_head(struct reader *r) {
    struct diff *d = r->d;
    size_t length;
    char *line = next_line(r, &length);
    if (!line || strcmp(line, "HYDRA_DIFF\t1")) return false;
    while ((line = next_line(r, &length)) != NULL) {
        if (starts(line, "ERROR\t")) { copy_field(d->error, sizeof(d->error), line + 6, length - 6U); return true; }
        if (starts(line, "BASE\t")) {
            size_t commit = strcspn(line + 5, "\t");
            copy_field(d->base, sizeof(d->base), line + 5, commit);
            if (line[5U + commit]) copy_field(d->base_name, sizeof(d->base_name), line + 6 + commit, length - 6U - commit);
        } else if (starts(line, "LEFT\t")) {
            char *name = line + 5;
            d->left = (unsigned)strtoul(name, &name, 10);
            if (*name == '\t') copy_field(d->left_name, sizeof(d->left_name), name + 1, strlen(name + 1));
        } else if (starts(line, "PATCH\t")) { d->cut = !strcmp(line + 6, "cut"); return d->base[0] != '\0'; }
    }
    return false;
}

struct diff *diff_parse(char *text, size_t length) {
    struct reader r;
    memset(&r, 0, sizeof(r));
    r.d = calloc(1U, sizeof(*r.d));
    if (!r.d) { free(text); return NULL; }
    r.d->text = text; r.d->length = length;
    if (!read_head(&r)) { diff_free(r.d); return NULL; }
    if (!r.d->error[0]) read_patch(&r);
    if (r.failed) { diff_free(r.d); return NULL; }
    mark_changes(r.d);
    sum_files(r.d);
    return r.d;
}

/* ---- finding the way ------------------------------------------------------------ */

size_t diff_file_of(const struct diff *d, size_t line) {
    size_t i;
    for (i = 0; i < d->file_count; i++) if (line >= d->files[i].first && line < d->files[i].first + d->files[i].count) return i;
    return d->file_count;
}

/* Whether a run of changed lines begins at this row. */
static bool change_begins(const struct diff *d, size_t line) {
    if (!diff_changed(&d->lines[line])) return false;
    return !line || !diff_changed(&d->lines[line - 1U]) || diff_file_of(d, line) != diff_file_of(d, line - 1U);
}

size_t diff_change_step(const struct diff *d, size_t line, int direction) {
    size_t at = line;
    while (direction > 0 ? at + 1U < d->line_count : at > 0) {
        at = direction > 0 ? at + 1U : at - 1U;
        if (diff_changed(&d->lines[at]) && change_begins(d, at)) return at;
    }
    return line;
}

unsigned diff_change_number(const struct diff *d, size_t line) {
    size_t file = diff_file_of(d, line), i;
    unsigned number = 0;
    if (file == d->file_count) return 0;
    for (i = d->files[file].first; i <= line; i++)
        number += diff_changed(&d->lines[i]) && (i == d->files[file].first || !diff_changed(&d->lines[i - 1U]));
    return number;
}

/* Whether this row reads as text and has a number on that side: which one, or 0. */
static int reads_as(const struct diff *d, const struct diff_line *line, bool before, const char *text, size_t length) {
    if (line->kind == DIFF_GAP || line->length != length || memcmp(d->text + line->text, text, length)) return 0;
    return before ? line->before : line->after;
}

static int distance(int a, int b) { return a > b ? a - b : b - a; }

size_t diff_locate(const struct diff *d, const char *path, bool before, int number, const char *text) {
    size_t i, k, best = SIZE_MAX, length = strlen(text);
    int nearest = 0;
    for (i = 0; i < d->file_count; i++) {
        const struct diff_file *f = &d->files[i];
        if (strcmp(f->path, path)) continue;
        for (k = f->first; d->lines && k < f->first + f->count; k++) {
            int at = reads_as(d, &d->lines[k], before, text, length);
            if (!at) continue;
            if (best == SIZE_MAX || distance(at, number) < nearest) { best = k; nearest = distance(at, number); }
        }
    }
    return best;
}
