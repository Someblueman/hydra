#include "diff_page.h"
#include "attention.h"
#include "inbox.h"
#include "actions.h"
#include "diff.h"
#include "outline.h"
#include "plan_view.h"
#include "remote_view.h"
#include "terminals.h"
#include <fcntl.h>
/* Notes on the lines of a diff: keeping them, finding their lines again and
 * sending them to the agent. See diff_page.h. */

/* ---- the list ---------------------------------------------------------------- */

static void note_drop(struct native_diff *p, size_t i) {
    free(p->notes[i].text);
    memmove(&p->notes[i], &p->notes[i + 1U], (p->note_count - i - 1U) * sizeof(p->notes[0]));
    p->note_count--;
}

void diff_notes_clear(struct native_diff *p) {
    while (p->note_count) note_drop(p, p->note_count - 1U);
    p->seen_count = 0;
}

size_t diff_note_on(const struct native_diff *p, size_t line) {
    size_t i;
    for (i = 0; i < p->note_count; i++) if (p->notes[i].line == line) return i;
    return SIZE_MAX;
}

size_t diff_notes_unsent(const struct native_diff *p) {
    size_t i, count = 0;
    for (i = 0; i < p->note_count; i++) count += !p->notes[i].sent;
    return count;
}

/* What the line reads, whole characters of it. */
static void quote_line(const struct native_diff *p, const struct diff_line *line, char *out, size_t size) {
    text_set(out, size, "%.*s", (int)line->length, p->diff->text + line->text);
}

static bool note_add(struct native_diff *p, size_t line, const char *text) {
    const struct diff_line *at = &p->diff->lines[line];
    struct diff_note *n = &p->notes[p->note_count];
    if (p->note_count == DIFF_NOTES) return false;
    memset(n, 0, sizeof(*n));
    if (!(n->text = strdup(text))) return false;
    copy_text(n->path, sizeof(n->path), p->diff->files[diff_file_of(p->diff, line)].path);
    quote_line(p, at, n->quote, sizeof(n->quote));
    n->before = at->kind == DIFF_REMOVED;
    n->number = n->before ? at->before : at->after;
    n->line = line;
    p->note_count++;
    return true;
}

bool diff_note_set(struct native_diff *p, size_t line, const char *text) {
    size_t i = diff_note_on(p, line);
    char *copy;
    if (!text[strspn(text, " \n")]) { if (i != SIZE_MAX) note_drop(p, i); return true; }
    if (i == SIZE_MAX) return note_add(p, line, text);
    if (!(copy = strdup(text))) return false;
    free(p->notes[i].text);
    p->notes[i].text = copy; p->notes[i].sent = p->notes[i].leaving = false;
    return true;
}

/* The row that stands for a note whose line is gone: the first of its file. */
static size_t file_row(const struct diff *d, const char *path) {
    size_t i;
    for (i = 0; i < d->file_count; i++) if (!strcmp(d->files[i].path, path) && d->files[i].count) return d->files[i].first;
    return SIZE_MAX;
}

/* A quote cut to its buffer is compared as far as it goes. */
static size_t note_row(const struct native_diff *p, const struct diff_note *n) {
    size_t row = diff_locate(p->diff, n->path, n->before, n->number, n->quote), i;
    char text[TEXT];
    if (row != SIZE_MAX || strlen(n->quote) + 4U < sizeof(n->quote)) return row;
    for (i = 0; i < p->diff->line_count; i++) {
        quote_line(p, &p->diff->lines[i], text, sizeof(text));
        if (!strcmp(text, n->quote) && !strcmp(p->diff->files[diff_file_of(p->diff, i)].path, n->path)) return i;
    }
    return SIZE_MAX;
}

void diff_notes_place(struct native_diff *p) {
    size_t i;
    if (!p->diff) return;
    for (i = p->note_count; i-- > 0;) {
        struct diff_note *n = &p->notes[i];
        n->line = note_row(p, n);
        if (n->line != SIZE_MAX) n->number = n->before ? p->diff->lines[n->line].before : p->diff->lines[n->line].after;
        else if (n->sent) note_drop(p, i);
        else n->line = file_row(p->diff, n->path);
    }
}

/* ---- files seen ---------------------------------------------------------------- */

static size_t seen_index(const struct native_diff *p, const char *path) {
    size_t i;
    for (i = 0; i < p->seen_count; i++) if (!strcmp(p->seen[i].path, path)) return i;
    return SIZE_MAX;
}

/* A file that changed since it was seen is not seen any more. */
bool diff_file_seen(const struct native_diff *p, const struct diff_file *f) {
    size_t i = seen_index(p, f->path);
    return i != SIZE_MAX && p->seen[i].revision == f->revision;
}

static void seen_set(struct native_diff *p, const char *path, uint64_t revision) {
    size_t i = seen_index(p, path);
    if (i == SIZE_MAX) { if (p->seen_count == DIFF_SEEN) return; i = p->seen_count++; }
    copy_text(p->seen[i].path, sizeof(p->seen[i].path), path);
    p->seen[i].revision = revision;
}

void diff_file_toggle_seen(struct native_diff *p, const struct diff_file *f) {
    if (diff_file_seen(p, f)) p->seen[seen_index(p, f->path)] = p->seen[--p->seen_count];
    else seen_set(p, f->path, f->revision);
}

/* ---- the file ------------------------------------------------------------------- */

/* Rows of tabbed fields, with line breaks, tabs and backslashes escaped:
 * NOTE side number state path quote text (state: open, leaving, sent), and SEEN revision path. */
#define NOTES_HEADER "HYDRA_DIFF_NOTES\t1\n"
#define NOTES_ROW (4U * DIFF_NOTE_TEXT + 2U * SOURCE_TEXT)

/* They belong to the head, not to one run of its agent: a restarted agent
 * still gets the notes written before. */
static bool notes_path(const struct head *h, char *out, size_t size) {
    if (!h || head_remote(h) || h->source[0] != '/' || !h->instance[0]) return false;
    text_set(out, size, "%s/diff-notes", h->source);
    return true;
}

/* Hydra 5.0 and earlier kept them with the agent's run. */
static FILE *notes_open(const struct head *h) {
    char path[2U * SOURCE_TEXT];
    FILE *file;
    if (!notes_path(h, path, sizeof(path))) return NULL;
    if ((file = fopen(path, "r")) != NULL) return file;
    text_set(path, sizeof(path), "%s/instances/%s/diff-notes", h->source, h->instance);
    return fopen(path, "r");
}

static void field_write(FILE *file, const char *text) {
    (void)fputc('\t', file);
    for (; *text; text++) {
        if (*text == '\n') (void)fputs("\\n", file);
        else if (*text == '\t') (void)fputs("\\t", file);
        else if (*text == '\\') (void)fputs("\\\\", file);
        else (void)fputc(*text, file);
    }
}

/* Undoes field_write in place and returns the field after this one. */
static char *field_read(char **at) {
    char *field = *at, *out = field, *in = field;
    while (*in && *in != '\t' && *in != '\n') {
        if (*in == '\\' && in[1]) { in++; *out++ = *in == 'n' ? '\n' : *in == 't' ? '\t' : *in; in++; }
        else *out++ = *in++;
    }
    *at = *in == '\t' ? in + 1 : in;
    *out = '\0';
    return field;
}

static void note_read(struct native_diff *p, char *at) {
    struct diff_note *n = &p->notes[p->note_count];
    const char *state;
    if (p->note_count == DIFF_NOTES) return;
    memset(n, 0, sizeof(*n));
    n->before = !strcmp(field_read(&at), "before");
    n->number = (int)strtol(field_read(&at), NULL, 10);
    state = field_read(&at);
    n->sent = !strcmp(state, "sent"); n->leaving = !strcmp(state, "leaving");
    copy_text(n->path, sizeof(n->path), field_read(&at));
    copy_text(n->quote, sizeof(n->quote), field_read(&at));
    n->line = SIZE_MAX;
    if ((n->text = strdup(field_read(&at))) != NULL) p->note_count++;
}

void diff_notes_read(struct native_diff *p, const struct head *h) {
    char *row = malloc(NOTES_ROW), *at;
    FILE *file;
    diff_notes_clear(p);
    if (row && (file = notes_open(h)) != NULL) {
        bool ours = fgets(row, (int)NOTES_ROW, file) && !strcmp(row, NOTES_HEADER);
        while (ours && fgets(row, (int)NOTES_ROW, file)) {
            if (!strncmp(row, "NOTE\t", 5U)) note_read(p, row + 5);
            else if (!strncmp(row, "SEEN\t", 5U)) {
                uint64_t revision;
                at = row + 5;
                revision = strtoull(field_read(&at), NULL, 16);
                seen_set(p, field_read(&at), revision);
            }
        }
        (void)fclose(file);
    }
    free(row);
}

static void rows_write(const struct native_diff *p, FILE *file) {
    size_t i;
    (void)fputs(NOTES_HEADER, file);
    for (i = 0; i < p->note_count; i++) {
        const struct diff_note *n = &p->notes[i];
        (void)fprintf(file, "NOTE\t%s\t%d\t%s", n->before ? "before" : "after", n->number, n->sent ? "sent" : n->leaving ? "leaving" : "open");
        field_write(file, n->path); field_write(file, n->quote); field_write(file, n->text);
        (void)fputc('\n', file);
    }
    for (i = 0; i < p->seen_count; i++) {
        (void)fprintf(file, "SEEN\t%llx", (unsigned long long)p->seen[i].revision);
        field_write(file, p->seen[i].path);
        (void)fputc('\n', file);
    }
}

/* Written beside the old file and moved over it, so a reader sees one or the other. */
bool diff_notes_write(const struct native_diff *p, const struct head *h) {
    char path[2U * SOURCE_TEXT], next[2U * SOURCE_TEXT + 16U];
    FILE *file;
    bool ok;
    int fd;
    if (!notes_path(h, path, sizeof(path))) return false;
    snprintf(next, sizeof(next), "%s.XXXXXX", path);
    if ((fd = mkstemp(next)) < 0) return false;
    if (!(file = fdopen(fd, "w"))) { (void)close(fd); (void)unlink(next); return false; }
    rows_write(p, file);
    ok = !ferror(file);
    ok = fclose(file) == 0 && ok && rename(next, path) == 0;
    if (!ok) (void)unlink(next);
    return ok;
}

/* ---- sending ------------------------------------------------------------------------ */

static void note_write(FILE *out, const struct diff_note *n, size_t number) {
    const char *at = n->text, *end;
    (void)fprintf(out, "\n%zu. %s:%d%s\n   %c %s\n", number, n->path, n->number, n->before ? " (removed line)" : "",
                  n->before ? '-' : '>', n->quote + strspn(n->quote, " \t"));
    for (; at; at = *end ? end + 1 : NULL) {
        end = at + strcspn(at, "\n");
        (void)fprintf(out, "   %.*s\n", (int)(end - at), at);
    }
}

char *diff_notes_message(const struct native_diff *p) {
    char *text = NULL;
    size_t length = 0, i, count = 0;
    FILE *out = open_memstream(&text, &length);
    if (!out) return NULL;
    (void)fprintf(out, "I reviewed the changes on %s. %s:\n", p->branch, diff_notes_unsent(p) == 1U ? "One note" : "My notes");
    for (i = 0; i < p->note_count; i++) if (!p->notes[i].sent) note_write(out, &p->notes[i], ++count);
    if (fclose(out) != 0) { free(text); return NULL; }
    return text;
}

static void mark_sent(struct app *app) {
    const struct head *h = diff_head(app);
    size_t i;
    for (i = 0; i < app->diff->note_count; i++) app->diff->notes[i].sent = true;
    if (h) (void)diff_notes_write(app->diff, h);
}

/* The agent's prompt has the notes on this branch that were on their way.
 * One written or changed since is still to be sent. */
void diff_notes_typed(struct app *app, const char *branch) {
    const struct head *h = head_for_branch(app, branch);
    struct native_diff *p = app->diff, *kept = NULL;
    size_t i;
    if (!p || strcmp(p->branch, branch)) {
        if (!h || !(p = kept = calloc(1U, sizeof(*kept)))) return;
        diff_notes_read(p, h);
    }
    for (i = 0; i < p->note_count; i++) if (p->notes[i].leaving) { p->notes[i].sent = true; p->notes[i].leaving = false; }
    if (h) (void)diff_notes_write(p, h);
    if (kept) { diff_notes_clear(kept); free(kept); }
}

/* Typing them waits for the agent's terminal; only then are they sent. Which
 * ones left is on file too: the page may show another head by then. */
static void notes_leave(struct app *app, struct native_terminal *t) {
    const struct head *h = diff_head(app);
    size_t i;
    for (i = 0; i < app->diff->note_count; i++) app->diff->notes[i].leaving = !app->diff->notes[i].sent;
    copy_text(t->notes_branch, sizeof(t->notes_branch), app->diff->branch);
    t->notes_entry = t->outbox_count;
    if (h) (void)diff_notes_write(app->diff, h);
}

/* Who gets the notes: the head's own agent, or for a head whose agent has
 * ended the one that planned the run it belongs to. */
static const struct head *receiver(const struct app *app) {
    const struct head *h = diff_head(app);
    size_t run = h && head_headless(h) ? head_owner_run(app, h, NULL) : SIZE_MAX;
    size_t owner = run == SIZE_MAX ? SIZE_MAX : run_owner_head(app, run);
    return owner == SIZE_MAX ? h : &app->model.heads[owner];
}

/* Why the notes cannot go to the agent now; NULL when they can. */
static const char *refusal(const struct head *h) {
    if (!h) return "Hydra no longer lists this head; the notes stay here";
    if (head_headless(h)) return "This head's agent has ended and has no conversation; the notes stay here";
    if (!strcmp(h->waiting, "permission") || !strcmp(h->waiting, "question"))
        return "The agent waits for an answer first (2 opens Inbox); the notes stay here";
    return NULL;
}

/* An agent whose turn is over gets the notes as its next message. Any other
 * finds them typed into its prompt, where Enter sends them: only the user can
 * see whether it is ready for them. */
void diff_notes_send(struct app *app) {
    const struct head *found = receiver(app);
    struct native_terminal *t;
    struct head h;
    const char *why = refusal(found);
    char *text;
    if (why) { toast(app, KT_TOAST_WARNING, why); return; }
    /* The model may be replaced while a command runs. */
    h = *found;
    if (!(text = diff_notes_message(app->diff))) { toast(app, KT_TOAST_ERROR, "Not enough memory to write the notes"); return; }
    if (!strcmp(h.waiting, "turn") && !strcmp(h.waiting_reply, "prompt")) {
        if (inbox_reply_send(app, &h, text)) mark_sent(app);
    } else if (native_plan_converse(app, found, text, false, true)) {
        if ((t = native_terminal_for_head(app, &h)) != NULL) notes_leave(app, t);
        toast(app, KT_TOAST_INFO, "The notes go into the agent's prompt; Enter there sends them");
    } else toast(app, KT_TOAST_ERROR, app->notice[0] ? app->notice : "The agent's terminal did not open; the notes stay here");
    free(text);
}
