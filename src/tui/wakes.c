#include "internal.h"
#include "attention.h"
#include "inbox.h"
#include "../hydra_text.h"
/* Events and wakes that need the user: see wakes.h. */

#define WAKES_SECONDS 10
#define WAKES_BUDGET_MS 20000L
#define WAKE_FIELDS 10

static struct native_wakes *wakes_of(struct app *app) {
    if (!app->wakes && (app->wakes = calloc(1U, sizeof(*app->wakes))) != NULL) app->wakes->job.fd = -1;
    return app->wakes;
}

void wakes_destroy(struct app *app) {
    if (!app->wakes) return;
    native_capture_destroy(&app->wakes->job);
    free(app->wakes->list);
    free(app->wakes);
    app->wakes = NULL;
}

/* ---- the answer ------------------------------------------------------------ */

static size_t split(char *line, char *fields[WAKE_FIELDS]) {
    size_t count = 0;
    line[strcspn(line, "\n")] = '\0';
    while (line && count < WAKE_FIELDS) {
        fields[count++] = line;
        if ((line = strchr(line, '\t')) != NULL) *line++ = '\0';
    }
    return count;
}

/* The names are passed back to hydra, so they are whole or the row is refused. */
static bool take_event(struct wake_item *w, char *const f[WAKE_FIELDS]) {
    memset(w, 0, sizeof(*w));
    w->kind = strcmp(f[3], "waiting") ? WAKE_NOT_STARTED : WAKE_ASKS;
    w->member = !strcmp(f[4], "member");
    (void)hydra_text_show(w->title, sizeof(w->title), f[6]);
    (void)hydra_text_show(w->url, sizeof(w->url), f[7]);
    (void)hydra_text_show(w->problem, sizeof(w->problem), f[8]);
    (void)hydra_text_show(w->task, sizeof(w->task), f[9]);
    return f[2][0] && hydra_text_copy(w->wake, sizeof(w->wake), f[1]) && hydra_text_copy(w->id, sizeof(w->id), f[2]) &&
        hydra_text_copy(w->when, sizeof(w->when), f[5]);
}

static bool take_broken(struct wake_item *w, char *const f[WAKE_FIELDS]) {
    memset(w, 0, sizeof(*w));
    w->kind = WAKE_BROKEN;
    (void)hydra_text_show(w->problem, sizeof(w->problem), f[3]);
    return hydra_text_copy(w->wake, sizeof(w->wake), f[1]) && hydra_text_copy(w->when, sizeof(w->when), f[2]);
}

/* seen counts every item; those past the room are read and left out. */
struct answer { struct wake_item *list, spare; size_t seen; bool whole; };

static struct wake_item *next_item(struct answer *a) {
    size_t at = a->seen++;
    return at < WAKE_ITEMS ? &a->list[at] : &a->spare;
}

static bool take_row(char *line, struct answer *a) {
    char *f[WAKE_FIELDS];
    size_t fields = split(line, f);
    if (fields == 10U && !strcmp(f[0], "V")) return take_event(next_item(a), f);
    if (fields == 4U && !strcmp(f[0], "B")) return take_broken(next_item(a), f);
    if (fields == 2U && !strcmp(f[0], "T") && a->seen) {
        struct wake_item *w = a->seen <= WAKE_ITEMS ? &a->list[a->seen - 1U] : &a->spare;
        text_append(w->text, sizeof(w->text), "%s\n", f[1]);
        return true;
    }
    if (fields == 1U && !strcmp(f[0], "END")) { a->whole = true; return true; }
    return fields == 2U && !strcmp(f[0], "HYDRA_WAKES") && !strcmp(f[1], "1");
}

bool wakes_accept(struct app *app, FILE *input) {
    struct native_wakes *wakes = wakes_of(app);
    struct answer *a = calloc(1U, sizeof(*a));
    char line[16500];
    bool good = wakes && a && (a->list = calloc(WAKE_ITEMS, sizeof(*a->list))) != NULL;
    while (good && !a->whole && fgets(line, sizeof(line), input)) good = take_row(line, a);
    good = good && a->whole;
    if (good) {
        free(wakes->list);
        wakes->list = a->list;
        wakes->count = a->seen < WAKE_ITEMS ? a->seen : WAKE_ITEMS;
    } else if (a) free(a->list);
    free(a);
    return good;
}

/* Whether the project ever had a wake, so that the CLI is not started for
 * nothing. Heads live beside the wakes in the project's state. */
static bool project_has_wakes(const struct app *app) {
    char path[SOURCE_TEXT + 16];
    size_t i;
    for (i = 0; i < app->model.head_count; i++) {
        const struct head *h = &app->model.heads[i];
        if (head_remote(h) || !h->head_id[0] || h->source[0] != '/') continue;
        return snprintf(path, sizeof(path), "%s/../../wakes", h->source) < (int)sizeof(path) && access(path, F_OK) == 0;
    }
    /* Without a head nothing names the project's state; the CLI knows it. */
    return true;
}

void wakes_tick(struct app *app, bool request) {
    char *argv[] = {(char *)app->hydra, (char *)"wake", (char *)"tui-data", NULL};
    struct native_wakes *wakes = wakes_of(app);
    FILE *input;
    if (!wakes) return;
    if (wakes->job.pid && native_capture_step(&wakes->job) && (input = native_capture_take(&wakes->job)) != NULL) {
        (void)wakes_accept(app, input);
        fclose(input);
    }
    if (!request || wakes->job.pid || app->fleet || !app->snapshot_at) return;
    if (wakes->asked && time(NULL) - wakes->asked < WAKES_SECONDS) return;
    wakes->asked = time(NULL);
    if (project_has_wakes(app)) (void)native_capture_start(&wakes->job, argv, WAKES_BUDGET_MS);
}

/* ---- on screen --------------------------------------------------------------- */

void wake_lines(struct app *app, const struct wake_item *w, char *title, size_t size, char *line, size_t line_size) {
    char age[48];
    epoch_age_text(w->when, age, sizeof(age));
    if (w->kind == WAKE_BROKEN) {
        text_set(title, size, "Wake cannot check: %s", w->wake);
        text_set(line, line_size, "%s%s%s", age, dot(app), w->problem);
        return;
    }
    text_set(title, size, "%s: %s", w->kind == WAKE_ASKS ? "Event to allow" : "Agent not started", w->title[0] ? w->title : w->id);
    text_set(line, line_size, "%s%swake %s%s%s", age, dot(app), w->wake, dot(app), w->kind == WAKE_ASKS ? "by someone outside the project" : w->problem);
}

/* Someone else's text, each of its lines marked. */
static void quoted(struct app *app, const char *text) {
    char line[sizeof(((struct wake_item *)0)->text) + 4U];
    while (*text && app->line < app->limit) {
        size_t length = strcspn(text, "\n");
        text_set(line, sizeof(line), "| %.*s", (int)length, text);
        paragraph(app, line, KT_BASE);
        text += length + (text[length] == '\n');
    }
}

void wake_summary(struct app *app, const struct wake_item *w) {
    char text[512];
    if (w->kind == WAKE_BROKEN)
        text_set(text, sizeof(text), "The wake %s could not look for events, so it starts no agents now. It tries again at its next check.", w->wake);
    else if (w->kind == WAKE_ASKS)
        text_set(text, sizeof(text), "The wake %s found this. It comes from someone outside the project, so no agent starts until you allow it. "
                 "The agent gets the text below: read all of it with r and look for instructions that you would not give.", w->wake);
    else text_set(text, sizeof(text), "The wake %s wanted to start an agent for this, which failed. Hydra does not try again by itself.", w->wake);
    paragraph(app, text, KT_BASE);
    inbox_choices(app);
    if (app->line < app->limit) app->line++;
    if (w->problem[0]) labelled(app, "Problem", w->problem, KT_WARNING);
    if (w->kind == WAKE_BROKEN) return;
    if (w->url[0]) labelled(app, "Address", w->url, KT_BASE);
    labelled(app, "Task", w->task, KT_BASE);
    if (app->line < app->limit) app->line++;
    quoted(app, w->title);
    if (w->text[0]) { quoted(app, "\n"); quoted(app, w->text); }
}

void wake_technical(struct app *app, const struct wake_item *w) {
    labelled(app, "Wake", w->wake, KT_BASE);
    if (w->id[0]) labelled(app, "Event", w->id, KT_BASE);
    if (w->id[0]) labelled(app, "From", w->member ? "member" : "outsider", KT_BASE);
    if (w->problem[0]) labelled(app, "Problem", w->problem, KT_WARNING);
}

void wake_read(struct app *app, const struct wake_item *w) {
    char text[sizeof(app->result_text)], title[96];
    text_set(title, sizeof(title), "What the wake %s found", w->wake);
    text_set(text, sizeof(text), "%s\n%s%s\n%s%s%s", w->title, w->url, w->url[0] ? "\n" : "", w->text, w->problem[0] ? "\nProblem: " : "", w->problem);
    show_result(app, title, text);
}

/* ---- actions --------------------------------------------------------------------- */

bool wake_applies(const struct wake_item *w, enum key_action action) {
    if (w->kind == WAKE_BROKEN) return action == KEY_INBOX_CHECK;
    return action == KEY_INBOX_APPROVE || action == KEY_INBOX_REJECT || action == KEY_INBOX_REVIEW;
}

const char *wake_words(const struct wake_item *w, enum key_action action) {
    if (action == KEY_INBOX_APPROVE) return w->kind == WAKE_ASKS ? "Start an agent for it" : "Try again to start an agent";
    if (action == KEY_INBOX_REVIEW) return "Read all of it";
    if (action == KEY_INBOX_REJECT) return "Put it away; no agent starts";
    return action == KEY_INBOX_CHECK ? "Check again now" : NULL;
}

/* hydra wake <action> <wake> [<event>], its answer shown. */
static void run_wake(struct app *app, const char *action, const struct wake_item *w, const char *failed) {
    char output[8192], *argv[] = {(char *)app->hydra, (char *)"wake", (char *)action, (char *)w->wake, w->id[0] ? (char *)w->id : NULL, NULL};
    if (run_captured(app, argv, output, sizeof(output), 120000L)) {
        action_failed(app, failed, output);
        show_result(app, failed, output[0] ? output : "The command produced no output.");
    } else {
        output[strcspn(output, "\n")] = '\0';
        toast(app, KT_TOAST_SUCCESS, output);
    }
    app->wakes->asked = 0;
    native_observations_tick(app, true);
}

void wake_perform(struct app *app, const struct wake_item *listed, enum key_action action) {
    /* The list may be read again while the question is open. */
    struct wake_item *w = malloc(sizeof(*w));
    char body[1024];
    if (!w) return;
    *w = *listed;
    text_set(body, sizeof(body), "Start an agent for this event?\n\n%.300s\n\nIt gets a head of its own and is told to:\n%.400s",
             w->title[0] ? w->title : w->id, w->task);
    if (action == KEY_INBOX_CHECK) run_wake(app, "run", w, "The wake still cannot check");
    else if (action == KEY_INBOX_REJECT) run_wake(app, "dismiss", w, "Event not put away");
    else if (dialog_confirm(app, "Start an agent", body, "Start", false)) run_wake(app, "allow", w, "Agent not started");
    else copy_text(app->notice, sizeof(app->notice), "Not started; the event still waits.");
    free(w);
}
