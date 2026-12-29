#include "actions.h"
#include "observations.h"
#include "outline.h"
#include "plan_view.h"
#include "review.h"
#include "terminals.h"
#include "work.h"
#include "attention.h"
#include "inbox_internal.h"

/* Inbox: one list of what waits for a human, built from every source that
 * knows about such a thing, in sections ordered by what blocks work first:
 * decisions (approval requests, head approval gates, plans an agent
 * published), failures, results to review, agents whose terminal stopped or
 * whose state is unknown, repairs (recovery findings and attention items
 * Hydra cannot classify), the user's own actions that failed this session,
 * and a collapsed Seen group. Every item is acted on where it is listed; each
 * action asks first when it changes anything, and sends nothing when what it
 * was asked about changed while the question was open. */

struct native_inbox *inbox_of(struct app *app) {
    if (!app->inbox) app->inbox = calloc(1U, sizeof(*app->inbox));
    return app->inbox;
}

void inbox_destroy(struct app *app) { free(app->inbox); app->inbox = NULL; }

/* ---- moving -------------------------------------------------------------- */

static void select_row(struct app *app, struct native_inbox *in, size_t row) {
    in->chosen = true;
    in->selected_row = row;
    inbox_entry_key(app, in, in->rows[row], in->selected, sizeof(in->selected));
    in->detail_scroll = 0;
    if (app->attention) app->attention->feedback[0] = '\0';
}

static void move(struct app *app, int direction) {
    struct native_inbox *in = app->inbox;
    size_t row = in->selected_row;
    while (direction > 0 ? row + 1 < in->row_count : row > 0) {
        row = direction > 0 ? row + 1 : row - 1;
        if (inbox_row_selectable(in->rows[row])) { select_row(app, in, row); return; }
    }
}

void inbox_click(struct app *app, size_t row, unsigned button) {
    struct native_inbox *in = app->inbox;
    inbox_build(app);
    if (!in) return;
    if (button == 64U || button == 65U) { move(app, button == 64U ? -1 : 1); return; }
    if (button == 0U && row >= CHOICE_ROW(0)) { key_perform(app, (enum key_action)(row - CHOICE_ROW(0))); return; }
    if (button == 0U && row < in->row_count && inbox_row_selectable(in->rows[row])) { select_row(app, in, row); in->focus_detail = false; }
}

/* ---- what each item is about --------------------------------------------- */

static const struct attention_item *selected_item(struct app *app) {
    const struct inbox_entry *e = inbox_selected(app);
    return e && e->kind == INBOX_ATTENTION ? &app->attention->items[e->index] : NULL;
}

static bool run_open(const struct app *app, const char *run) {
    size_t i = run_index(app, run);
    const char *state;
    if (i == SIZE_MAX) return false;
    state = app->workflows->runs[i].state;
    return strcmp(state, "succeeded") && strcmp(state, "failed") && strcmp(state, "cancelled");
}

/* The head that planned a run, by branch; NULL when it is not listed. */
static const struct head *planning_head(struct app *app, const char *run) {
    size_t i = run_index(app, run);
    if (i == SIZE_MAX || !app->workflows->runs[i].planning[0]) return NULL;
    return head_for_branch(app, app->workflows->runs[i].planning);
}

/* The head that shows an epic: its own, or before it has one the proposer. */
static const struct head *epic_head(struct app *app, const struct epic_view *e) {
    const struct head *h = e->branch[0] ? head_for_branch(app, e->branch) : NULL;
    return h || !e->owner[0] ? h : head_for_branch(app, e->owner);
}

static const struct head *entry_head(struct app *app, const struct inbox_entry *e) {
    const char *branch = NULL;
    if (e->kind == INBOX_HEAD || e->kind == INBOX_WAIT) return &app->model.heads[e->index];
    if (e->kind == INBOX_PULL) branch = pull_of_entry(app, e->index)->branch;
    else if (e->kind == INBOX_EPIC) return epic_head(app, &app->epics->list[e->index]);
    else if (e->kind == INBOX_GATE) branch = app->inbox->gates[e->index].branch;
    else if (e->kind == INBOX_PLAN) branch = app->inbox->plans[e->index].branch;
    else if (e->kind == INBOX_RECOVERY) branch = app->model.recovery[e->index].label;
    else if (e->kind == INBOX_LAND) branch = app->workflows->heads[e->index].branch;
    return branch ? head_for_branch(app, branch) : NULL;
}

/* The finding behind an item: a recovery row, or the one folded into an
 * Agents item. */
static const struct recovery *entry_recovery(struct app *app, const struct inbox_entry *e) {
    size_t i;
    if (!e) return NULL;
    if (e->kind == INBOX_RECOVERY) return &app->model.recovery[e->index];
    if (e->kind != INBOX_HEAD) return NULL;
    for (i = 0; i < app->model.recovery_count; i++)
        if (!strcmp(app->model.recovery[i].kind, "dead-session") && !strcmp(app->model.recovery[i].label, app->model.heads[e->index].branch))
            return &app->model.recovery[i];
    return NULL;
}

/* ---- what applies --------------------------------------------------------- */

static bool attention_applies(const struct app *app, const struct attention_item *item, enum key_action action) {
    switch (action) {
    case KEY_INBOX_REVIEW: return true;
    case KEY_INBOX_SEEN: return true;
    case KEY_INBOX_APPROVE: case KEY_INBOX_REJECT: return attention_is_approval(item) && attention_present(item->request);
    case KEY_INBOX_RESUME: return attention_is_failure(item) && !app->fleet && run_open(app, item->run);
    case KEY_INBOX_RETURN: return attention_is_failure(item) && !app->fleet && planning_head((struct app *)app, item->run);
    case KEY_INBOX_GOTO: return run_index(app, item->run) != SIZE_MAX;
    default: return false;
    }
}

/* What was sent or put away is taken back with s before it is sent again. */
static bool pull_applies(const struct inbox_entry *e, enum key_action action) {
    if (action == KEY_INBOX_RETURN || action == KEY_INBOX_REVIEW) return e->section != INBOX_SEEN;
    return action == KEY_INBOX_GOTO || action == KEY_INBOX_SEEN;
}

static bool epic_applies(const struct epic_view *e, enum key_action action) {
    return action == KEY_INBOX_GOTO || (action == KEY_INBOX_APPROVE && epic_asks(e) == EPIC_ASKS_APPROVAL) ||
        (action == KEY_INBOX_LAND && epic_asks(e) == EPIC_ASKS_LANDING);
}

static bool entry_applies(struct app *app, const struct inbox_entry *e, enum key_action action) {
    const struct recovery *r = entry_recovery(app, e);
    switch (e->kind) {
    case INBOX_ATTENTION: return attention_applies(app, &app->attention->items[e->index], action);
    case INBOX_GATE: return (action == KEY_INBOX_APPROVE && app->inbox->gates[e->index].name[0]) || action == KEY_INBOX_GOTO;
    case INBOX_PLAN: return action == KEY_INBOX_APPROVE || action == KEY_INBOX_RETURN || action == KEY_INBOX_GOTO;
    case INBOX_HEAD:
        if (action == KEY_INBOX_CHECK) return r != NULL;
        return action == KEY_INBOX_GOTO || (action == KEY_INBOX_RESUME && head_terminal_gone(&app->model.heads[e->index]));
    case INBOX_RECOVERY:
        if (action == KEY_INBOX_REMOVE) return !strcmp(r->kind, "orphan-worktree") && !app->fleet;
        return action == KEY_INBOX_CHECK && r->action[0] && !inbox_user_finding(r);
    case INBOX_WAIT: return action == KEY_INBOX_GOTO || action == KEY_INBOX_SEEN || inbox_reply_applies(&app->model.heads[e->index], action);
    case INBOX_PULL: return pull_applies(e, action);
    case INBOX_EPIC: return epic_applies(&app->epics->list[e->index], action);
    case INBOX_WAKE: return wake_applies(&app->wakes->list[e->index], action);
    case INBOX_LAND: return action == KEY_INBOX_LAND || action == KEY_INBOX_GOTO;
    default: return action == KEY_INBOX_SEEN;
    }
}

static bool page_available(const struct app *app, enum inbox_page page) {
    const struct inbox_entry *e = inbox_selected((struct app *)app);
    if (page == INBOX_SUMMARY || page == INBOX_TECHNICAL) return e != NULL;
    return e && e->kind == INBOX_ATTENTION;
}

static bool review_applies(const struct app *app, enum key_action action) {
    bool active = native_review_active(app);
    if (action == KEY_REVIEW_RELOAD || action == KEY_REVIEW_REFERENCE) return selected_item((struct app *)app) != NULL;
    if (action == KEY_REVIEW_OPEN) return active && app->inbox->page == INBOX_REFERENCES;
    if (action == KEY_REVIEW_LOG) return active && native_review_has_log(app);
    if (action == KEY_REVIEW_NEXT_SECTION || action == KEY_REVIEW_PREVIOUS_SECTION) return active && app->inbox->page == INBOX_REVIEW;
    return active;
}

bool inbox_applies(const struct app *app, enum key_action action) {
    const struct inbox_entry *e;
    if (!app->inbox) return action == KEY_INBOX_UP || action == KEY_INBOX_DOWN;
    if (action >= KEY_REVIEW_UP && action <= KEY_REVIEW_RELOAD) return review_applies(app, action);
    switch (action) {
    case KEY_INBOX_UP: case KEY_INBOX_DOWN: return app->inbox->row_count > 0;
    case KEY_INBOX_PAGE_PREVIOUS: case KEY_INBOX_PAGE_NEXT: return inbox_selected((struct app *)app) != NULL;
    case KEY_INBOX_PANE: case KEY_INBOX_PANE_BACK: return inbox_selected((struct app *)app) != NULL;
    case KEY_INBOX_OPEN: return app->inbox->row_count > 0;
    default: break;
    }
    e = inbox_selected((struct app *)app);
    return e && entry_applies((struct app *)app, e, action);
}

enum key_chain_id inbox_chain(const struct app *app) {
    const struct native_inbox *in = app->inbox;
    if (in && (in->focus_detail || in->detail_open) && (in->page == INBOX_REVIEW || in->page == INBOX_REFERENCES))
        return KEY_CHAIN_REVIEW;
    return KEY_CHAIN_INBOX;
}

/* ---- actions --------------------------------------------------------------- */

/* Below 100 columns the detail replaces the list; at 100 and more it is
 * beside it and takes the keys. */
static void show_detail(struct app *app, struct native_inbox *in) {
    if (app->cols < 100) in->detail_open = true;
    else in->focus_detail = true;
}

/* Enter on a wait whose detail is on screen: what the agent asks, whole. */
static bool show_request(struct app *app, const struct head *h) {
    char text[sizeof(app->result_text)], title[TEXT + 32];
    const struct head copy = *h;
    h = &copy;
    if (!inbox_read_request(app, h, text, sizeof(text), NULL)) return true;
    if (!text[0]) return false;
    snprintf(title, sizeof(title), "%s: %.200s", head_turn_over(h) ? "What the agent said" : "What the agent asks", h->branch);
    show_result(app, title, text);
    return true;
}

static void open_entry(struct app *app, struct native_inbox *in) {
    const struct inbox_entry *e = inbox_selected(app);
    size_t row = in->selected_row < in->row_count ? in->rows[in->selected_row] : 0;
    if (row == INBOX_ROW_GROUP) { in->seen_open = !in->seen_open; inbox_build(app); return; }
    if (!e) return;
    if (e->kind == INBOX_FAILED_ACTION) { show_result(app, app->failed[e->index].title, app->failed[e->index].output); return; }
    if (e->kind == INBOX_WAIT && (app->cols >= 100 || in->detail_open) && show_request(app, &app->model.heads[e->index])) return;
    if (e->kind == INBOX_WAKE && app->wakes->list[e->index].id[0] && (app->cols >= 100 || in->detail_open)) { wake_read(app, &app->wakes->list[e->index]); return; }
    show_detail(app, in);
}

static bool refuse_stale(struct app *app) {
    char text[TEXT + 64];
    if (!app->attention || !app->attention->stale) return false;
    snprintf(text, sizeof(text), "This item is from an old list; reading it again failed: %.180s", app->attention->error);
    toast(app, KT_TOAST_ERROR, text);
    return true;
}

static void review_entry(struct app *app, struct native_inbox *in) {
    const struct attention_item *item = selected_item(app);
    const struct inbox_entry *e = inbox_selected(app);
    struct native_review_identity id;
    if (e && e->kind == INBOX_PULL) { pull_review(app, e->index); return; }
    if (e && e->kind == INBOX_WAKE) { wake_read(app, &app->wakes->list[e->index]); return; }
    if (!item || refuse_stale(app)) return;
    attention_review_identity(item, &id);
    native_review_open(app, &id);
    in->page = INBOX_REVIEW;
    show_detail(app, in);
}

static void seen_entry(struct app *app) {
    const struct inbox_entry *e = inbox_selected(app);
    if (!e) return;
    if (e->kind == INBOX_ATTENTION) {
        attention_toggle_seen(app, e->index);
        if (app->attention->feedback[0]) toast(app, KT_TOAST_SUCCESS, app->attention->feedback);
    } else if (e->kind == INBOX_WAIT) inbox_toggle_wait(app->inbox, &app->model.heads[e->index]);
    else if (e->kind == INBOX_WAKE) wake_perform(app, &app->wakes->list[e->index], KEY_INBOX_SEEN);
    else if (e->kind == INBOX_PULL) pull_toggle_seen(app, e->index);
    else if (e->kind == INBOX_FAILED_ACTION) app->failed[e->index].dismissed = !app->failed[e->index].dismissed;
    inbox_build(app);
}

/* A request on another machine: decided through its host's receiver. */
static bool remote_item(const struct app *app, const struct attention_item *item) {
    return app->fleet || (attention_present(item->host) && strcmp(item->host, "local") && attention_present(item->task));
}

static const struct task_observation *fleet_task(const struct app *app, const struct attention_item *d) {
    size_t i;
    for (i = 0; i < app->model.task_count; i++)
        if (!strcmp(app->model.tasks[i].host, d->host) && !strcmp(app->model.tasks[i].task_id, d->task)) return &app->model.tasks[i];
    return NULL;
}

/* Why a remote request cannot be decided now: its task is not observed, or
 * not freshly, or no longer waits on this request. NULL when it can. */
static const char *remote_refusal(const struct app *app, const struct attention_item *d, bool approve) {
    const struct task_observation *task = fleet_task(app, d);
    const char *reason;
    if (!task) return "its task is not in the latest observation of that host";
    if ((reason = native_fleet_task_refusal(app, task, approve ? 'Y' : 'N')) != NULL) return reason;
    if (strcmp(task->request_id, d->request)) return "the host reports a different request now";
    return NULL;
}

static bool decision_send(struct app *app, const struct attention_item *d, bool remote, const char *action) {
    struct task_observation task;
    const struct task_observation *found;
    if (!remote) return native_control_submit(app, d->run, action, d->request);
    if (!(found = fleet_task(app, d)) || !(found = native_fleet_task_current(app, found))) return false;
    task = *found;
    return native_fleet_control_submit(app, &task, action, d->request, task.spec_sha256);
}

static void decision_body(const struct attention_item *d, bool remote, bool approve, char *body, size_t size) {
    const char *effect = approve ? "continues: the waiting step may run" : "fails at this step and stops";
    char asks[ATTENTION_REASON + 8] = "";
    if (attention_present(d->detail)) snprintf(asks, sizeof(asks), "%s\n\n", d->detail);
    if (remote) snprintf(body, size, "%s %s on %s?\n\nTask %s %s.\n\nRequest %s. The host's receiver acts on exactly "
                         "this task, request and specification; if any of them changes before you confirm, nothing is sent.",
                         approve ? "Approve" : "Reject", d->step, d->host, d->task, effect, d->request);
    else snprintf(body, size, "%s %s?\n\n%sRun %s %s.\n\nRequest %s. If the run or request changes before you "
                  "confirm, nothing is sent.", approve ? "Approve" : "Reject", d->step, asks, d->run, effect, d->request);
}

/* Y and N on a request: the confirmation names the exact run, step and
 * request (and host, for remote work); the request is read again after it,
 * and nothing is sent when it changed or the list went stale meanwhile. A
 * remote request is decided only on a fresh observation of its task. */
static void decide(struct app *app, const struct attention_item *item, bool approve) {
    /* An exact copy of what the decision is about, held across the question. */
    struct attention_item d = *item;
    char body[1024];
    const char *refusal;
    bool remote = remote_item(app, item);
    if (refuse_stale(app)) return;
    if (remote && (refusal = remote_refusal(app, &d, approve)) != NULL) {
        snprintf(body, sizeof(body), "Not decided on %.60s: %.300s", d.host, refusal);
        toast(app, KT_TOAST_ERROR, body);
        return;
    }
    decision_body(&d, remote, approve, body, sizeof(body));
    if (!dialog_confirm(app, approve ? "Approve request" : "Reject request", body, approve ? "Approve" : "Reject", !approve)) {
        copy_text(app->notice, sizeof(app->notice), "Nothing was decided; the request still waits.");
        return;
    }
    if (attention_find(app, d.identity, d.revision) == SIZE_MAX || (remote && remote_refusal(app, &d, approve)) ||
        !decision_send(app, &d, remote, approve ? "approve" : "reject"))
        toast(app, KT_TOAST_ERROR, "Not sent: the request changed, went stale or its owner is unavailable.");
}

static void actor(char *out, size_t size) {
    const char *user = getenv("USER");
    copy_text(out, size, user && user[0] && strlen(user) < 64U && !strpbrk(user, "\t\n") ? user : "hydra-tui");
}

/* Y on a head's approval gate: hydra gate approve, as the user. */
static void approve_gate(struct app *app, size_t index) {
    struct inbox_gate gate = app->inbox->gates[index];
    char body[640], by[64], output[4096];
    char *argv[] = {(char *)app->hydra, "gate", "approve", gate.branch, "--name", gate.name, "--by", by, NULL};
    actor(by, sizeof(by));
    snprintf(body, sizeof(body), "Approve gate %s of %.120s?\n\nRecorded as approved by %s. Hydra refuses the approval if "
             "the head's commit or worktree changed since the gate's check passed.", gate.name, gate.branch, by);
    if (!dialog_confirm(app, "Approve gate", body, "Approve", false)) {
        copy_text(app->notice, sizeof(app->notice), "Gate not approved; nothing changed.");
        return;
    }
    if (run_captured(app, argv, output, sizeof(output), 30000L) == 0) {
        toast(app, KT_TOAST_SUCCESS, "Gate approved");
        native_observations_tick(app, true);
        return;
    }
    action_failed(app, "Approving a gate did not finish", output);
    show_result(app, "Gate not approved", output[0] ? output : "The command produced no output.");
}

static void approve_entry(struct app *app, const struct inbox_entry *e, bool approve) {
    char branch[TEXT];
    if (e->kind == INBOX_ATTENTION) { decide(app, &app->attention->items[e->index], approve); return; }
    if (!approve) return;
    if (e->kind == INBOX_EPIC) { epic_approve(app, &app->epics->list[e->index]); return; }
    if (e->kind == INBOX_GATE) { approve_gate(app, e->index); return; }
    copy_text(branch, sizeof(branch), app->inbox->plans[e->index].branch);
    plan_action_approve_published(app, branch);
}

/* R on a stopped terminal: hydra resume --terminal starts it again in the
 * worktree it had; the worktree is never created, reset or cleaned. */
static void restart_terminal(struct app *app, const struct head *h) {
    char branch[TEXT], body[512], output[8192];
    char *argv[] = {(char *)app->hydra, (char *)"resume", (char *)"--terminal", branch, NULL};
    copy_text(branch, sizeof(branch), h->branch);
    snprintf(body, sizeof(body), "Restart the terminal of %.120s?\n\nIt starts again in the same worktree with its agent; "
             "files are not changed.", branch);
    if (!dialog_confirm(app, "Restart terminal", body, "Restart", false)) {
        copy_text(app->notice, sizeof(app->notice), "Terminal not restarted; nothing changed.");
        return;
    }
    if (run_captured(app, argv, output, sizeof(output), 60000L) == 0) {
        snprintf(body, sizeof(body), "Terminal of %.120s restarted; o opens it in Work", branch);
        toast(app, KT_TOAST_SUCCESS, body);
        native_observations_tick(app, true);
        return;
    }
    action_failed(app, "Restarting a terminal did not finish", output);
    show_result(app, "Terminal not restarted; its worktree and files are unchanged", output);
}

static void resume_run(struct app *app, const struct attention_item *item) {
    char run[ATTENTION_TEXT], body[512];
    copy_text(run, sizeof(run), item->run);
    snprintf(body, sizeof(body), "Resume run %s?\n\nIts owner continues the steps that are ready. A decision alone "
             "resumes only a plan; this resumes any run.", run);
    if (!dialog_confirm(app, "Resume run", body, "Resume", false)) {
        copy_text(app->notice, sizeof(app->notice), "Control not submitted; nothing changed.");
        return;
    }
    if (!run_open(app, run) || !native_control_submit(app, run, "resume", "-"))
        toast(app, KT_TOAST_ERROR, "Not submitted: the run ended or its owner is unavailable.");
}

static void resume_entry(struct app *app, const struct inbox_entry *e) {
    if (e->kind == INBOX_HEAD) restart_terminal(app, &app->model.heads[e->index]);
    else if (e->kind == INBOX_ATTENTION && !refuse_stale(app)) resume_run(app, &app->attention->items[e->index]);
}

static void return_entry(struct app *app, const struct inbox_entry *e) {
    char branch[TEXT], run[ATTENTION_TEXT], what[ATTENTION_TEXT * 2];
    const struct attention_item *item;
    const struct head *h;
    if (e->kind == INBOX_PULL) { pull_send(app, e->index); return; }
    if (e->kind == INBOX_PLAN) {
        copy_text(branch, sizeof(branch), app->inbox->plans[e->index].branch);
        plan_action_return_published(app, branch);
        return;
    }
    item = &app->attention->items[e->index];
    if (!(h = planning_head(app, item->run))) return;
    copy_text(branch, sizeof(branch), h->branch);
    copy_text(run, sizeof(run), item->run);
    snprintf(what, sizeof(what), "%s of step %s", attention_item_title(item), item->step);
    plan_action_return_failure(app, branch, run, what);
}

/* o: the item's head or run in Work; Esc there comes back here. */
static void goto_entry(struct app *app, struct native_inbox *in, const struct inbox_entry *e) {
    const struct head *h = e->kind == INBOX_ATTENTION ? NULL : entry_head(app, e);
    size_t run = e->kind == INBOX_ATTENTION ? run_index(app, app->attention->items[e->index].run) : SIZE_MAX;
    int page = WORK_RUN;
    if (!h && run == SIZE_MAX) { copy_text(app->notice, sizeof(app->notice), "It is not listed in Work"); return; }
    app->task_row = false;
    if (h) { app->run_row = false; app->selected = (size_t)(h - app->model.heads); }
    else { app->run_row = true; run_show(app, run); run_set_expanded(app, run, true); }
    /* The page that answers the item: the Run page for a run, the Plan page
     * for a plan, the terminal for an agent that waits, the Details page for
     * another head. */
    if (e->kind == INBOX_WAIT || e->kind == INBOX_PULL) page = WORK_CONVERSATION;
    else if (e->kind == INBOX_EPIC) { page = WORK_EPIC; epic_show(app, &app->epics->list[e->index]); }
    else if (h) page = e->kind == INBOX_PLAN || e->kind == INBOX_LAND ? WORK_PLAN : WORK_DETAILS;
    work_open(app, page);
    in->jumped = true;
}

/* L on a result ready to land: hydra land <worker>, confirmed first. */
static void land_entry(struct app *app, const struct inbox_entry *e) {
    char worker[TEXT];
    if (e->kind == INBOX_EPIC) { epic_land(app, &app->epics->list[e->index]); return; }
    copy_text(worker, sizeof(worker), app->workflows->heads[e->index].branch);
    plan_action_land(app, worker);
    native_observations_tick(app, true);
}

static void page_step(struct app *app, struct native_inbox *in, int direction) {
    int page = (int)in->page, tries;
    for (tries = 0; tries < INBOX_PAGES; tries++) {
        page = (page + direction + INBOX_PAGES) % INBOX_PAGES;
        if (page_available(app, (enum inbox_page)page)) break;
    }
    in->page = (enum inbox_page)page;
    in->detail_scroll = 0;
}

static void pane(struct app *app, struct native_inbox *in) {
    if (app->cols < 100) in->detail_open = !in->detail_open;
    else in->focus_detail = !in->focus_detail;
}

/* The keys of the review pages, as review.c takes them. */
static char review_char(enum key_action action) {
    static const char keys[] = {
        [KEY_REVIEW_UP - KEY_REVIEW_UP] = 'k', [KEY_REVIEW_DOWN - KEY_REVIEW_UP] = 'j',
        [KEY_REVIEW_PAGE_DOWN - KEY_REVIEW_UP] = ' ', [KEY_REVIEW_PAGE_UP - KEY_REVIEW_UP] = 'b',
        [KEY_REVIEW_TOP - KEY_REVIEW_UP] = 'g', [KEY_REVIEW_END - KEY_REVIEW_UP] = 'G',
        [KEY_REVIEW_NEXT_SECTION - KEY_REVIEW_UP] = 'n', [KEY_REVIEW_PREVIOUS_SECTION - KEY_REVIEW_UP] = 'N',
        [KEY_REVIEW_OPEN - KEY_REVIEW_UP] = '\r', [KEY_REVIEW_REFERENCE - KEY_REVIEW_UP] = '+',
        [KEY_REVIEW_LOG - KEY_REVIEW_UP] = 'L'};
    return keys[action - KEY_REVIEW_UP];
}

static void review_perform(struct app *app, struct native_inbox *in, enum key_action action) {
    if (action == KEY_REVIEW_RELOAD) { review_entry(app, in); return; }
    if (action == KEY_REVIEW_REFERENCE && !native_review_active(app)) review_entry(app, in);
    (void)native_review_key(app, review_char(action), in->page == INBOX_REFERENCES);
}

static void entry_perform(struct app *app, struct native_inbox *in, const struct inbox_entry *e, enum key_action action) {
    const struct recovery *r = entry_recovery(app, e);
    if (e->kind == INBOX_WAIT && inbox_reply_applies(&app->model.heads[e->index], action)) {
        inbox_reply_perform(app, &app->model.heads[e->index], action);
        return;
    }
    if (e->kind == INBOX_WAKE) { wake_perform(app, &app->wakes->list[e->index], action); return; }
    switch (action) {
    case KEY_INBOX_APPROVE: case KEY_INBOX_REJECT: approve_entry(app, e, action == KEY_INBOX_APPROVE); break;
    case KEY_INBOX_RESUME: resume_entry(app, e); break;
    case KEY_INBOX_RETURN: return_entry(app, e); break;
    case KEY_INBOX_GOTO: goto_entry(app, in, e); break;
    case KEY_INBOX_LAND: land_entry(app, e); break;
    case KEY_INBOX_CHECK: if (r) recovery_check_action(app, (size_t)(r - app->model.recovery)); break;
    case KEY_INBOX_REMOVE: if (r) recovery_remove_action(app, (size_t)(r - app->model.recovery)); break;
    default: break;
    }
}

static bool navigation_perform(struct app *app, struct native_inbox *in, enum key_action action) {
    switch (action) {
    case KEY_INBOX_UP: case KEY_INBOX_DOWN: move(app, action == KEY_INBOX_DOWN ? 1 : -1); return true;
    case KEY_INBOX_OPEN: open_entry(app, in); return true;
    case KEY_INBOX_REVIEW: review_entry(app, in); return true;
    case KEY_INBOX_SEEN: seen_entry(app); return true;
    case KEY_INBOX_PANE: case KEY_INBOX_PANE_BACK: pane(app, in); return true;
    case KEY_INBOX_PAGE_PREVIOUS: case KEY_INBOX_PAGE_NEXT: page_step(app, in, action == KEY_INBOX_PAGE_NEXT ? 1 : -1); return true;
    default: return false;
    }
}

bool inbox_perform(struct app *app, enum key_action action) {
    struct native_inbox *in;
    const struct inbox_entry *e;
    if (action < KEY_REVIEW_UP || action > KEY_INBOX_LAST) return false;
    if (!(in = inbox_of(app))) return true;
    inbox_build(app);
    if (!inbox_applies(app, action)) return true;
    /* Whatever the user did, the selection is now theirs to keep. */
    in->chosen = true;
    if (action <= KEY_REVIEW_RELOAD) { review_perform(app, in, action); return true; }
    if (navigation_perform(app, in, action)) return true;
    if ((e = inbox_selected(app)) != NULL) entry_perform(app, in, e, action);
    inbox_build(app);
    return true;
}

bool inbox_back(struct app *app) {
    struct native_inbox *in = app->inbox;
    if (!in) return false;
    if ((in->page == INBOX_REVIEW || in->page == INBOX_REFERENCES) && native_review_back(app)) return true;
    if (in->focus_detail || in->detail_open) { in->focus_detail = in->detail_open = false; return true; }
    return false;
}
