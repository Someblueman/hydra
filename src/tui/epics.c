#include "internal.h"
#include "actions.h"
#include "capture.h"
#include "observations.h"
#include "remote_view.h"
#include "work.h"
#include "epics.h"
#include "step_graph.h"
/* The epics of this project and the actions on them: see epics.h. */

/* Parts change when a run ends or the user acts; the CLI asks Git for each. */
#define EPICS_SECONDS 4
#define EPICS_BUDGET_MS 20000L
#define EPIC_FIELDS 9

static struct native_epics *epics_of(struct app *app) {
    if (!app->epics && (app->epics = calloc(1U, sizeof(*app->epics))) != NULL) app->epics->job.fd = -1;
    return app->epics;
}

void epics_destroy(struct app *app) {
    if (!app->epics) return;
    native_capture_destroy(&app->epics->job);
    free(app->epics->list);
    free(app->epics);
    app->epics = NULL;
}

/* ---- the answer ------------------------------------------------------------ */

static size_t split(char *line, char *fields[EPIC_FIELDS]) {
    size_t count = 0;
    line[strcspn(line, "\n")] = '\0';
    while (line && count < EPIC_FIELDS) {
        fields[count++] = line;
        if ((line = strchr(line, '\t')) != NULL) *line++ = '\0';
    }
    return count;
}

/* "-" stands for a field without a value. */
static void take(char *out, size_t size, const char *value) { copy_text(out, size, strcmp(value, "-") ? value : ""); }

static bool take_epic(struct epic_view *e, char *const f[EPIC_FIELDS]) {
    memset(e, 0, sizeof(*e));
    take(e->id, sizeof(e->id), f[1]);
    take(e->state, sizeof(e->state), f[2]);
    e->done = (unsigned)strtoul(f[3], NULL, 10);
    take(e->owner, sizeof(e->owner), f[5]);
    take(e->branch, sizeof(e->branch), f[6]);
    copy_text(e->goal, sizeof(e->goal), f[7]);
    return e->id[0] != '\0';
}

static bool take_part(struct epic_view *e, char *const f[EPIC_FIELDS]) {
    struct epic_row *p;
    if (e->count >= EPIC_PARTS) return false;
    p = &e->part[e->count++];
    take(p->id, sizeof(p->id), f[1]);
    take(p->state, sizeof(p->state), f[2]);
    take(p->needs, sizeof(p->needs), f[3]);
    take(p->branch, sizeof(p->branch), f[4]);
    take(p->run, sizeof(p->run), f[5]);
    take(p->worker, sizeof(p->worker), f[6]);
    take(p->host, sizeof(p->host), f[7]);
    copy_text(p->next, sizeof(p->next), f[8]);
    return p->id[0] != '\0';
}

static bool take_goal(struct epic_view *e, char *const f[EPIC_FIELDS]) {
    e->goal_pass = (unsigned)strtoul(f[1], NULL, 10);
    e->goal_total = (unsigned)strtoul(f[2], NULL, 10);
    take(e->goal_measured, sizeof(e->goal_measured), f[4]);
    return e->goal_total != 0 && e->goal_pass <= e->goal_total;
}

struct answer { struct epic_view *list; size_t count, room; bool whole; };

static struct epic_view *next_epic(struct answer *a) {
    if (a->count == a->room) {
        size_t room = a->room ? 2U * a->room : 4U;
        struct epic_view *grown = realloc(a->list, room * sizeof(*grown));
        if (!grown) return NULL;
        a->list = grown;
        a->room = room;
    }
    return &a->list[a->count++];
}

/* One row; whole is set by the last one. */
static bool take_row(char *line, struct answer *a) {
    char *f[EPIC_FIELDS];
    size_t fields = split(line, f);
    if (fields == 8U && !strcmp(f[0], "E")) {
        struct epic_view *e = next_epic(a);
        return e && take_epic(e, f);
    }
    if (fields == 9U && !strcmp(f[0], "P")) return a->count && take_part(&a->list[a->count - 1U], f);
    if (fields == 5U && !strcmp(f[0], "G")) return a->count && take_goal(&a->list[a->count - 1U], f);
    /* Each criterion; the page shows only their count. */
    if (fields == 6U && !strcmp(f[0], "C")) return a->count != 0;
    if (fields == 1U && !strcmp(f[0], "END")) { a->whole = true; return true; }
    return fields == 2U && !strcmp(f[0], "HYDRA_EPICS") && !strcmp(f[1], "1");
}

bool epics_accept(struct app *app, FILE *input) {
    struct native_epics *epics = epics_of(app);
    struct answer a = {0};
    char line[8192];
    bool good = epics != NULL;
    while (good && !a.whole && fgets(line, sizeof(line), input)) good = take_row(line, &a);
    if (!good || !a.whole) { free(a.list); return false; }
    free(epics->list);
    epics->list = a.list;
    epics->count = a.count;
    return true;
}

/* Whether the project ever had an epic, so that the CLI is not started for
 * nothing. Heads live beside the epics in the project's state. */
static bool project_has_epics(const struct app *app) {
    char path[SOURCE_TEXT + 16];
    size_t i;
    for (i = 0; i < app->model.head_count; i++) {
        const struct head *h = &app->model.heads[i];
        if (head_remote(h) || !h->head_id[0] || h->source[0] != '/') continue;
        snprintf(path, sizeof(path), "%s/../../epics", h->source);
        return access(path, F_OK) == 0;
    }
    return false;
}

static void epics_finish(struct app *app) {
    FILE *input = native_capture_take(&app->epics->job);
    if (input) { (void)epics_accept(app, input); fclose(input); }
}

void epics_tick(struct app *app, bool request) {
    char *argv[] = {(char *)app->hydra, (char *)"epic", (char *)"--tui-data", NULL};
    struct native_epics *epics = epics_of(app);
    if (!epics) return;
    if (epics->job.pid && native_capture_step(&epics->job)) epics_finish(app);
    if (!request || epics->job.pid || app->fleet || !app->snapshot_at) return;
    if (epics->asked && time(NULL) - epics->asked < EPICS_SECONDS) return;
    epics->asked = time(NULL);
    if (project_has_epics(app)) (void)native_capture_start(&epics->job, argv, EPICS_BUDGET_MS);
}

/* ---- whose epic ------------------------------------------------------------- */

static bool builds_on(const struct epic_view *e, const char *branch) {
    size_t i;
    if (!strcmp(e->branch, branch)) return true;
    for (i = 0; i < e->count; i++) if (!strcmp(e->part[i].branch, branch) || !strcmp(e->part[i].worker, branch)) return true;
    return false;
}

const struct epic_view *epic_of_branch(const struct app *app, const char *branch) {
    const struct epic_view *proposed = NULL;
    size_t i;
    for (i = 0; app->epics && i < app->epics->count; i++) {
        const struct epic_view *e = &app->epics->list[i];
        if (builds_on(e, branch)) return e;
        /* A head may have proposed several: the one opened last from Inbox,
         * else the latest that is not landed. */
        if (strcmp(e->owner, branch) || (proposed && !strcmp(e->state, "landed"))) continue;
        proposed = e;
        if (strcmp(e->state, "landed") && !strcmp(e->id, app->epics->picked_in)) return e;
    }
    return proposed;
}

void epic_show(struct app *app, const struct epic_view *e) {
    copy_text(app->epics->picked_in, sizeof(app->epics->picked_in), e->id);
    app->epics->picked[0] = '\0';
}

bool epic_holds(const struct app *app, const char *branch) {
    size_t i, p;
    for (i = 0; app->epics && i < app->epics->count; i++)
        for (p = 0; p < app->epics->list[i].count; p++) if (!strcmp(app->epics->list[i].part[p].worker, branch)) return true;
    return false;
}

const struct epic_view *epic_selected(const struct app *app) {
    const struct head *h = app->run_row || app->fleet ? NULL : selected_head((struct app *)app);
    return h && !head_remote(h) ? epic_of_branch(app, h->branch) : NULL;
}

bool epic_leads(const struct app *app) {
    const struct epic_view *e = epic_selected(app);
    const struct head *h = e ? selected_head((struct app *)app) : NULL;
    return h && (!strcmp(h->branch, e->branch) || (!strcmp(h->branch, e->owner) && strcmp(e->state, "landed")));
}

/* ---- what it asks -------------------------------------------------------------- */

static bool troubled(const struct epic_row *p) { return !strcmp(p->state, "failed") || !strcmp(p->state, "conflict"); }

enum epic_ask epic_asks(const struct epic_view *e) {
    size_t i;
    if (!strcmp(e->state, "proposed") || !strcmp(e->state, "changed")) return EPIC_ASKS_APPROVAL;
    if (!strcmp(e->state, "finished")) return EPIC_ASKS_LANDING;
    for (i = 0; !strcmp(e->state, "running") && i < e->count; i++) if (troubled(&e->part[i])) return EPIC_ASKS_HELP;
    return EPIC_ASKS_NOTHING;
}

void epic_troubled(const struct epic_view *e, char *out, size_t size) {
    size_t i, total = 0, index = 0;
    out[0] = '\0';
    for (i = 0; i < e->count; i++) total += troubled(&e->part[i]);
    for (i = 0; i < e->count; i++) if (troubled(&e->part[i])) step_graph_name(out, size, e->part[i].id, index++, total);
}

/* ---- actions --------------------------------------------------------------------- */

/* Reads the state again at once: an action changed it. */
static void ask_again(struct app *app) {
    app->epics->asked = 0;
    native_observations_tick(app, true);
}

/* hydra epic <action> <subject> [<option> <value>], its answer shown. */
static void run_epic(struct app *app, const char *action, const char *subject, const char *option, const char *value, const char *title) {
    char output[8192];
    char *argv[] = {(char *)app->hydra, (char *)"epic", (char *)action, (char *)subject, (char *)option, (char *)value, NULL};
    if (run_captured(app, argv, output, sizeof(output), 120000L)) {
        action_failed(app, title, output);
        show_result(app, title, output[0] ? output : "The command produced no output.");
    } else {
        output[strcspn(output, "\n")] = '\0';
        toast(app, KT_TOAST_SUCCESS, output);
    }
    ask_again(app);
}

/* The review of an epic as the CLI prints it; the digest at its end is what
 * an approval names. */
static bool read_review(struct app *app, const char *id, char *out, size_t size, char digest[65]) {
    static const char mark[] = "\nAutomation passes --accept ";
    char *argv[] = {(char *)app->hydra, (char *)"epic", (char *)"show", (char *)id, NULL};
    const char *at;
    digest[0] = '\0';
    if (run_captured(app, argv, out, size, 60000L)) {
        show_result(app, "This epic cannot be approved", out);
        return false;
    }
    if ((at = strstr(out, mark)) != NULL) snprintf(digest, 65, "%.64s", at + sizeof(mark) - 1U);
    return true;
}

static void show_plans(struct app *app, const struct epic_view *e) {
    char review[65536], digest[65], title[96];
    snprintf(title, sizeof(title), "Epic %s", e->id);
    if (read_review(app, e->id, review, sizeof(review), digest)) show_result(app, title, review);
}

void epic_approve(struct app *app, const struct epic_view *e) {
    char review[65536], digest[65], id[33], body[1024];
    size_t i, stops = 0;
    copy_text(id, sizeof(id), e->id);
    for (i = 0; i < e->count; i++) stops += strstr(e->part[i].next, "plans it with you") != NULL;
    snprintf(body, sizeof(body), "Run the epic %s?\n\n%.300s\n\n%zu parts; v on the Epic page shows every plan. "
             "Independent parts run side by side. ", id, e->goal, e->count);
    if (stops) text_append(body, sizeof(body), "%zu of them stop%s for you to plan. ", stops, stops == 1U ? "s" : "");
    text_append(body, sizeof(body), "Results collect on %s-epic; your branch does not change until you land it.", id);
    if (!read_review(app, id, review, sizeof(review), digest)) return;
    if (!digest[0]) { copy_text(app->notice, sizeof(app->notice), "This version of the epic is approved already."); ask_again(app); return; }
    if (!dialog_confirm(app, "Approve epic", body, "Approve", false)) {
        copy_text(app->notice, sizeof(app->notice), "Not approved; nothing ran.");
        return;
    }
    run_epic(app, "approve", id, "--accept", digest, "Epic not approved");
}

void epic_land(struct app *app, const struct epic_view *e) {
    char id[33], body[512];
    copy_text(id, sizeof(id), e->id);
    snprintf(body, sizeof(body), "Land the epic %s?\n\nHydra merges the results of its %zu parts into your current branch and "
             "keeps %s-epic. Nothing is pushed.", id, e->count, id);
    if (!dialog_confirm(app, "Land epic", body, "Land", false)) {
        copy_text(app->notice, sizeof(app->notice), "Not landed; nothing was changed.");
        return;
    }
    run_epic(app, "land", id, NULL, NULL, "Epic not landed");
}

/* ---- the page's keys ---------------------------------------------------------------- */

/* The part the page shows: the picked one, else the first that wants the
 * user, else the first that runs, else the last. */
size_t epic_part_shown(const struct app *app, const struct epic_view *e) {
    static const char *const states[] = {"conflict", "failed", "asking", "proposed", "planning", "stopped", "running", "ready"};
    size_t i, s;
    for (i = 0; !strcmp(app->epics->picked_in, e->id) && i < e->count; i++) if (!strcmp(e->part[i].id, app->epics->picked)) return i;
    for (s = 0; s < sizeof(states) / sizeof(states[0]); s++)
        for (i = 0; i < e->count; i++) if (!strcmp(e->part[i].state, states[s])) return i;
    return e->count - 1U;
}

static void pick(struct app *app, const struct epic_view *e, size_t at) {
    copy_text(app->epics->picked, sizeof(app->epics->picked), e->part[at].id);
    copy_text(app->epics->picked_in, sizeof(app->epics->picked_in), e->id);
    if (app->workspace) app->workspace->scroll[WORK_EPIC] = 0;
}

/* Enter: the planning conversation or the plan of the part, else its run. */
static void open_part(struct app *app, const struct epic_row *p) {
    const struct head *h = p->branch[0] ? head_for_branch(app, p->branch) : NULL;
    size_t i;
    if (h && !p->run[0]) {
        app->run_row = app->task_row = false;
        app->selected = (size_t)(h - app->model.heads);
        if (!strcmp(p->state, "proposed")) work_open(app, WORK_PLAN);
        else { work_open(app, -1); work_focus_conversation(app); }
        return;
    }
    for (i = 0; p->run[0] && app->workflows && i < app->workflows->run_count; i++) {
        if (strcmp(app->workflows->runs[i].id, p->run)) continue;
        app->run_row = true; app->task_row = false;
        run_show(app, i);
        work_open(app, WORK_RUN);
        return;
    }
    notice_set(app, p->run[0] || p->branch[0] ? "%s is not listed in Work now" : "%s has not started", p->id);
}

static bool state_is(const struct epic_view *e, const char *state) { return !strcmp(e->state, state); }

static void retry_part(struct app *app, const struct epic_view *e, const struct epic_row *p) {
    char id[33], part[33], body[256];
    copy_text(id, sizeof(id), e->id); copy_text(part, sizeof(part), p->id);
    snprintf(body, sizeof(body), "Run the plan of %s again?\n\nIt starts from the epic's branch as it is now, on new branches.", part);
    if (dialog_confirm(app, "Try again", body, "Run", false)) run_epic(app, "retry", part, "--epic", id, "Part not started");
}

bool epic_key_applies(const struct app *app, enum key_action action) {
    const struct epic_view *e = epic_selected(app);
    if (!e || !e->count) return false;
    switch (action) {
    case KEY_EPIC_APPROVE: return epic_asks(e) == EPIC_ASKS_APPROVAL;
    case KEY_EPIC_LAND: return state_is(e, "finished");
    case KEY_EPIC_RETRY: return !strcmp(e->part[epic_part_shown(app, e)].state, "failed");
    case KEY_EPIC_PAUSE: return !state_is(e, "proposed") && !state_is(e, "finished") && !state_is(e, "landed");
    case KEY_EPIC_READ: return !state_is(e, "landed");
    default: return true;
    }
}

void epic_key(struct app *app, enum key_action action) {
    const struct epic_view *e = epic_selected(app);
    size_t at;
    char id[33];
    if (!e || !e->count) return;
    if (!epic_key_applies(app, action)) { work_selection_notice(app, "That does not apply to this part or epic now"); return; }
    at = epic_part_shown(app, e);
    copy_text(id, sizeof(id), e->id);
    switch (action) {
    case KEY_EPIC_UP: pick(app, e, at ? at - 1U : 0); break;
    case KEY_EPIC_DOWN: pick(app, e, at + 1U < e->count ? at + 1U : at); break;
    case KEY_EPIC_OPEN: open_part(app, &e->part[at]); break;
    case KEY_EPIC_READ: show_plans(app, e); break;
    case KEY_EPIC_APPROVE: epic_approve(app, e); break;
    case KEY_EPIC_LAND: epic_land(app, e); break;
    case KEY_EPIC_RETRY: retry_part(app, e, &e->part[at]); break;
    default: run_epic(app, state_is(e, "paused") || epic_asks(e) == EPIC_ASKS_HELP ? "continue" : "pause", id, NULL, NULL, "Epic not changed"); break;
    }
}
