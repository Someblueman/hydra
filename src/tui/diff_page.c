#include "diff_page.h"
#include "actions.h"
#include "capture.h"
#include "diff.h"
#include "outline.h"
#include "plan_view.h"
#include "remote_view.h"
#include "run_text.h"
#include "terminals.h"
#include "work.h"
/* The diff page: which head it shows, reading its changes while it is open,
 * and its keys. See diff_page.h. */

/* While the page is open the changes are read again this often: the agent
 * may still be at work. */
#define DIFF_SECONDS 5
#define DIFF_BUDGET_MS 20000L

const struct diff_file *diff_file_now(const struct native_diff *p) {
    size_t file = p && p->diff ? diff_file_of(p->diff, p->cursor) : 0;
    return p && p->diff && file < p->diff->file_count ? &p->diff->files[file] : NULL;
}

const struct head *diff_head(const struct app *app) {
    return app->diff ? head_for_branch(app, app->diff->branch) : NULL;
}

void diff_destroy(struct app *app) {
    if (!app->diff) return;
    native_capture_destroy(&app->diff->job);
    diff_notes_clear(app->diff);
    diff_free(app->diff->diff);
    free(app->diff);
    app->diff = NULL;
}

/* ---- the cursor ------------------------------------------------------------------- */

static bool selectable(const struct diff *d, size_t line) { return d->lines[line].kind != DIFF_GAP; }

/* The row itself, or the nearest after or before it that can be selected. */
static size_t settle(const struct diff *d, size_t line) {
    size_t at;
    if (!d->line_count) return 0;
    if (line >= d->line_count) line = d->line_count - 1U;
    for (at = line; at < d->line_count; at++) if (selectable(d, at)) return at;
    for (at = line; at > 0; at--) if (selectable(d, at - 1U)) return at - 1U;
    return line;
}

static void cursor_step(struct native_diff *p, int rows) {
    const struct diff_file *f = diff_file_now(p);
    size_t at = p->cursor, last;
    if (!f) return;
    last = f->first + f->count - 1U;
    while (rows) {
        size_t next = at;
        do next = rows > 0 ? next + 1U : next - 1U; while (next >= f->first && next <= last && !selectable(p->diff, next));
        /* next wraps below the first row of the first file. */
        if (next < f->first || next > last || next == SIZE_MAX) break;
        at = next;
        rows += rows > 0 ? -1 : 1;
    }
    p->cursor = at;
}

/* The first change of a file is where reading it starts. */
static void file_show(struct native_diff *p, size_t file) {
    const struct diff_file *f = &p->diff->files[file];
    size_t line = f->first;
    while (line + 1U < f->first + f->count && !diff_changed(&p->diff->lines[line])) line++;
    if (f->count) p->cursor = settle(p->diff, diff_changed(&p->diff->lines[line]) ? line : f->first);
}

static void file_step(struct native_diff *p, int direction) {
    size_t count = p->diff->file_count, file = diff_file_of(p->diff, p->cursor), tries;
    for (tries = 0; tries < count; tries++) {
        file = (file + (direction > 0 ? 1U : count - 1U)) % count;
        if (p->diff->files[file].count) { file_show(p, file); return; }
    }
}

/* ---- reading ------------------------------------------------------------------------ */

/* The row of the new reading that the cursor's line became; SIZE_MAX: none. */
static size_t cursor_again(const struct native_diff *p, const struct diff *next) {
    const struct diff *old = p->diff;
    const struct diff_line *l;
    size_t row;
    bool before;
    char *text;
    if (!old || p->cursor >= old->line_count) return SIZE_MAX;
    l = &old->lines[p->cursor];
    before = l->kind == DIFF_REMOVED;
    if (!(text = malloc((size_t)l->length + 1U))) return SIZE_MAX;
    memcpy(text, old->text + l->text, l->length); text[l->length] = '\0';
    row = diff_locate(next, old->files[diff_file_of(old, p->cursor)].path, before, before ? l->before : l->after, text);
    free(text);
    return row;
}

/* Puts a new reading on screen; the cursor stays on the line it was on. */
static void replace(struct native_diff *p, struct diff *next) {
    struct diff *old = p->diff;
    size_t row, shown = p->cursor - p->top;
    if (old && next->length == old->length && !memcmp(next->text, old->text, old->length)) { diff_free(next); return; }
    row = cursor_again(p, next);
    p->diff = next;
    if (row != SIZE_MAX) { p->cursor = row; p->top = row > shown ? row - shown : 0; }
    else if (!old && next->file_count) { p->cursor = 0; p->top = 0; if (next->files[0].count) file_show(p, 0); }
    else p->cursor = settle(next, p->cursor);
    diff_free(old);
    diff_notes_place(p);
}

/* The whole of a file as text; NULL when it cannot be read. */
static char *read_all(FILE *file, size_t *length) {
    char *text = NULL;
    long size;
    *length = 0;
    if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || size > (long)MAX_DATA_BYTES || fseek(file, 0, SEEK_SET) != 0) return NULL;
    if (!(text = malloc((size_t)size + 1U))) return NULL;
    *length = fread(text, 1U, (size_t)size, file);
    text[*length] = '\0';
    return text;
}

static bool take_document(struct native_diff *p, FILE *input) {
    size_t length;
    char *text = input ? read_all(input, &length) : NULL;
    struct diff *next = text ? diff_parse(text, length) : NULL;
    if (input) (void)fclose(input);
    if (next) replace(p, next);
    p->failed = !next;
    return next != NULL;
}

static void read_start(struct app *app) {
    char *argv[] = {(char *)app->hydra, (char *)"tui", (char *)"--diff-data", app->diff->branch, NULL};
    app->diff->read_at = time(NULL);
    if (!native_capture_start(&app->diff->job, argv, DIFF_BUDGET_MS)) app->diff->failed = true;
}

/* A note being written holds the lines still. */
void diff_tick(struct app *app, bool request) {
    struct native_diff *p = app->diff;
    if (!p) return;
    if (p->job.pid && !native_capture_step(&p->job)) return;
    if (p->job.pid) {
        FILE *input = native_capture_take(&p->job);
        if (p->writing) { if (input) (void)fclose(input); }
        else (void)take_document(p, input);
    }
    if (request && app->view == VIEW_DIFF && !p->writing && time(NULL) - p->read_at >= DIFF_SECONDS) read_start(app);
}

void diff_reread(struct app *app) {
    if (app->diff && app->view == VIEW_DIFF && !app->diff->job.pid && !app->diff->writing) read_start(app);
}

/* ---- opening ------------------------------------------------------------------------- */

/* The branch d shows for the selection: a head's own; on the Run page that of
 * the step; for a run the branch that holds its result, else its step's. */
static const struct head *step_head(const struct app *app) {
    const struct workflow_model *m = app->workflows;
    size_t steps[KT_GRAPH_MAX_NODES], count = 0;
    const char *head;
    /* workflow_node counts within the selected run's own steps. */
    if (m && app->workflow_run < m->run_count) count = workflow_nodes(m, app->workflow_run, steps);
    if (count > KT_GRAPH_MAX_NODES || app->workflow_node >= count) return NULL;
    head = m->nodes[steps[app->workflow_node]].head;
    return head[0] ? head_for_branch(app, head) : NULL;
}

static const struct head *target(const struct app *app) {
    const struct head *step = app->run_row || work_focused_page(app) == WORK_RUN ? step_head(app) : NULL, *result = NULL;
    char branch[TEXT];
    if (step && work_focused_page(app) == WORK_RUN) return step;
    if (!app->run_row) return selected_head((struct app *)app);
    if (app->workflows && app->workflow_run < app->workflows->run_count && run_result_branch(app, app->workflow_run, branch, sizeof(branch)))
        result = head_for_branch(app, branch);
    return result ? result : step;
}

bool diff_applies(const struct app *app) {
    const struct head *h = app->task_row ? NULL : target(app);
    return h && !head_remote(h);
}

static bool page_open(struct app *app, const char *branch) {
    const struct head *h = head_for_branch(app, branch);
    if (!app->diff || strcmp(app->diff->branch, branch) || (h && strcmp(app->diff->instance, h->instance))) {
        diff_destroy(app);
        if (!(app->diff = calloc(1U, sizeof(*app->diff)))) { toast(app, KT_TOAST_ERROR, "Not enough memory to show the changes"); return false; }
        app->diff->job.fd = -1;
        copy_text(app->diff->branch, sizeof(app->diff->branch), branch);
        if (h) { copy_text(app->diff->instance, sizeof(app->diff->instance), h->instance); diff_notes_read(app->diff, h); }
    }
    app->view = VIEW_DIFF;
    app->help = app->result_open = app->diagnostics = false;
    work_selection_notice_clear(app);
    return true;
}

void diff_open(struct app *app) {
    const struct head *h = app->task_row ? NULL : target(app);
    if (!h) { work_selection_notice(app, "Select a head to see what it changed"); return; }
    if (head_remote(h)) { work_selection_notice(app, "The changes of a head on another host are not shown here yet; a attaches to it"); return; }
    if (page_open(app, h->branch) && app->program) diff_reread(app);
}

bool diff_page_load(struct app *app, const char *branch, const char *path) {
    FILE *input = fopen(path, "r");
    if (!input) return false;
    if (!page_open(app, branch)) { (void)fclose(input); return false; }
    return take_document(app->diff, input);
}

/* ---- writing a note ------------------------------------------------------------------- */

static void note_begin(struct native_diff *p) {
    size_t i = diff_note_on(p, p->cursor);
    text_set(p->draft, sizeof(p->draft), "%s", i == SIZE_MAX ? "" : p->notes[i].text);
    kt_textarea_init(&p->input, p->draft, sizeof(p->draft));
    p->input.placeholder = "What should the agent know about this line?";
    p->input.focused = true;
    p->writing = true;
}

static void note_keep(struct app *app) {
    struct native_diff *p = app->diff;
    p->writing = false;
    if (!diff_note_set(p, p->cursor, p->draft)) toast(app, KT_TOAST_ERROR, "This diff has all the notes it can hold; send them first");
    else if (diff_head(app) && !diff_notes_write(p, diff_head(app)))
        toast(app, KT_TOAST_WARNING, "The note is not saved: it is lost when Hydra closes");
}

bool diff_writing(const struct app *app) { return app->view == VIEW_DIFF && app->diff && app->diff->writing; }

static void draft_message(struct app *app, struct kt_msg *msg) {
    if (kt_textarea_update(&app->diff->input, msg, app->cmds) == KT_TEXTAREA_SUBMITTED) note_keep(app);
}

bool diff_text_event(struct app *app, const struct kt_event *e) {
    struct kt_msg msg;
    if (!diff_writing(app)) return false;
    if (kt_event_is(e, KT_KEY_ESCAPE, 0)) { app->diff->writing = false; return true; }
    memset(&msg, 0, sizeof(msg));
    msg.type = KT_MSG_KEY; msg.u.event = *e;
    draft_message(app, &msg);
    return true;
}

bool diff_text_paste(struct app *app, const char *bytes, size_t length) {
    if (!diff_writing(app)) return false;
    if (!kt_textarea_insert(&app->diff->input, bytes, length) && length) copy_text(app->notice, sizeof(app->notice), "The note is full");
    return true;
}

/* ---- keys ------------------------------------------------------------------------------ */

static bool ready(const struct app *app) { return app->diff && diff_file_now(app->diff) != NULL; }

/* The finished run this branch is the result of: it can land. */
static bool lands(const struct app *app) {
    const struct workflow_model *m = app->workflows;
    char branch[TEXT];
    size_t i;
    for (i = 0; m && app->diff && i < m->run_count; i++)
        if (!strcmp(m->runs[i].state, "succeeded") && run_result_branch(app, i, branch, sizeof(branch)) && !strcmp(branch, app->diff->branch)) return true;
    return false;
}

bool diff_action_applies(const struct app *app, enum key_action action) {
    const struct native_diff *p = app->diff;
    switch (action) {
    case KEY_DIFF_NOTE_REMOVE: return ready(app) && diff_note_on(p, p->cursor) != SIZE_MAX;
    case KEY_DIFF_SEND: return p && diff_notes_unsent(p) > 0;
    case KEY_DIFF_LAND: return lands(app);
    case KEY_DIFF_TALK: return diff_head(app) && !head_headless(diff_head(app));
    case KEY_DIFF_FILE_NEXT: case KEY_DIFF_FILE_PREVIOUS: return ready(app) && p->diff->file_count > 1U;
    default: return ready(app);
    }
}

/* Marks the file seen and goes on to the next that is not. */
static void seen_key(struct app *app) {
    struct native_diff *p = app->diff;
    const struct diff_file *f = diff_file_now(p);
    size_t file = diff_file_of(p->diff, p->cursor), i;
    diff_file_toggle_seen(p, f);
    if (diff_head(app)) (void)diff_notes_write(p, diff_head(app));
    if (!diff_file_seen(p, f)) return;
    for (i = 1; i < p->diff->file_count; i++) {
        size_t next = (file + i) % p->diff->file_count;
        if (p->diff->files[next].count && !diff_file_seen(p, &p->diff->files[next])) { file_show(p, next); return; }
    }
    copy_text(app->notice, sizeof(app->notice), "Every file is seen");
}

static void talk(struct app *app) {
    const struct head *h = diff_head(app);
    if (!h) return;
    app->run_row = app->task_row = false;
    app->selected = (size_t)(h - app->model.heads);
    enter_view(app, 7);
    work_selection_changed(app);
    if (native_terminal_attach(app)) native_workspace_show_terminal(app, true);
}

static void note_remove(struct app *app) {
    (void)diff_note_set(app->diff, app->diff->cursor, "");
    if (diff_head(app)) (void)diff_notes_write(app->diff, diff_head(app));
}

static void move(struct native_diff *p, enum key_action action) {
    int page = p->page_rows > 4 ? p->page_rows - 3 : 1;
    switch (action) {
    case KEY_DIFF_UP: cursor_step(p, -1); break;
    case KEY_DIFF_DOWN: cursor_step(p, 1); break;
    case KEY_DIFF_PAGE_UP: cursor_step(p, -page); break;
    case KEY_DIFF_PAGE_DOWN: cursor_step(p, page); break;
    case KEY_DIFF_CHANGE_NEXT: p->cursor = diff_change_step(p->diff, p->cursor, 1); break;
    case KEY_DIFF_CHANGE_PREVIOUS: p->cursor = diff_change_step(p->diff, p->cursor, -1); break;
    case KEY_DIFF_FILE_NEXT: file_step(p, 1); break;
    case KEY_DIFF_FILE_PREVIOUS: file_step(p, -1); break;
    default: break;
    }
}

bool diff_perform(struct app *app, enum key_action action) {
    if (action < KEY_DIFF_UP || action > KEY_DIFF_LAST || !diff_action_applies(app, action)) return action >= KEY_DIFF_UP && action <= KEY_DIFF_LAST;
    app->notice[0] = '\0';
    switch (action) {
    case KEY_DIFF_NOTE: note_begin(app->diff); break;
    case KEY_DIFF_NOTE_REMOVE: note_remove(app); break;
    case KEY_DIFF_SEND: diff_notes_send(app); break;
    case KEY_DIFF_SEEN: seen_key(app); break;
    case KEY_DIFF_LAND: plan_action_land(app, app->diff->branch); break;
    case KEY_DIFF_TALK: talk(app); break;
    default: move(app->diff, action); break;
    }
    return true;
}

void diff_click(struct app *app, size_t item, unsigned button) {
    struct native_diff *p = app->diff;
    if (!ready(app) || p->writing) return;
    if (button == 64U || button == 65U) { cursor_step(p, button == 64U ? -3 : 3); return; }
    if (button) return;
    if (item < p->diff->file_count) file_show(p, item);
    else if (item - p->diff->file_count < p->diff->line_count) p->cursor = settle(p->diff, item - p->diff->file_count);
}
