#include "../hydra_statistics.h"
#include "outline.h"
#include "plan_view.h"
#include "remote_view.h"
#include "review.h"
#include "run_text.h"
#include "terminals.h"
#include "attention.h"
#include "inbox_internal.h"
#include <dirent.h>

/* The items of Inbox: what asks for the user, in which section and order, and
 * which of them is selected. */

/* ---- what the state store says: gates and published plans --------------- */

static bool is_directory_path(const char *path) {
    struct stat st;
    return path[0] == '/' && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* directory/name in out; false when it does not fit. */
static bool child_path(char *out, size_t size, const char *directory, const char *name) {
    int length = snprintf(out, size, "%s/%s", directory, name);
    return length >= 0 && (size_t)length < size;
}

static bool child_file(const char *directory, const char *name) {
    char path[SOURCE_TEXT + 160];
    return child_path(path, sizeof(path), directory, name) && access(path, F_OK) == 0;
}

static bool gate_name(const char *name) {
    return name[0] && name[0] != '.' && strlen(name) < 64U && strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == strlen(name);
}

static void add_gate(struct native_inbox *in, const struct head *h, const char *name) {
    if (in->gate_count >= INBOX_GATES) return;
    copy_text(in->gates[in->gate_count].branch, sizeof(in->gates[0].branch), h->branch);
    copy_text(in->gates[in->gate_count++].name, sizeof(in->gates[0].name), name);
}

/* The gates under a head that are not approved yet, by name; one unnamed
 * item when the snapshot counts them but their records cannot be read here. */
static void head_gates(struct native_inbox *in, const struct head *h) {
    char directory[SOURCE_TEXT + 16], gate[SOURCE_TEXT + 96];
    DIR *stream = NULL;
    struct dirent *entry;
    size_t before = in->gate_count;
    if (child_path(directory, sizeof(directory), h->source, "gates") && is_directory_path(directory))
        stream = opendir(directory);
    if (!stream) { add_gate(in, h, ""); return; }
    while ((entry = readdir(stream)) != NULL && in->gate_count < INBOX_GATES) {
        if (!gate_name(entry->d_name)) continue;
        if (!child_path(gate, sizeof(gate), directory, entry->d_name)) continue;
        if (!is_directory_path(gate) || child_file(gate, "approved-at")) continue;
        add_gate(in, h, entry->d_name);
    }
    closedir(stream);
    if (in->gate_count == before) add_gate(in, h, "");
}

/* A run this head's plan launched at or after the draft was published. */
static bool plan_launched(const struct app *app, const struct head *h, time_t published) {
    size_t i;
    for (i = 0; app->workflows && i < app->workflows->run_count; i++) {
        const struct workflow_run *r = &app->workflows->runs[i];
        if (strcmp(r->planning, h->branch)) continue;
        if (hs_iso_time(r->created) >= (uint64_t)published) return true;
    }
    return false;
}

/* A draft the head's agent published that was neither sent back nor run. */
static void head_plan(struct app *app, struct native_inbox *in, const struct head *h) {
    char planning[SOURCE_TEXT + 16];
    struct stat st;
    if (in->plan_count >= INBOX_PLANS) return;
    if (snprintf(planning, sizeof(planning), "%s/planning", h->source) >= (int)sizeof(planning) || !is_directory_path(planning)) return;
    if (!plan_action_published(planning, &st) || plan_launched(app, h, st.st_mtime)) return;
    copy_text(in->plans[in->plan_count].branch, sizeof(in->plans[0].branch), h->branch);
    snprintf(in->plans[in->plan_count++].draft, sizeof(in->plans[0].draft), "%.500s/draft.json", planning);
}

void inbox_refresh(struct app *app) {
    struct native_inbox *in = inbox_of(app);
    size_t i;
    if (!in) return;
    in->gate_count = in->plan_count = 0;
    pulls_refresh(app);
    for (i = 0; !app->fleet && i < app->model.head_count; i++) {
        const struct head *h = &app->model.heads[i];
        if (h->gates > h->approved) head_gates(in, h);
        if (h->head_id[0] && is_directory_path(h->source)) head_plan(app, in, h);
    }
}

/* ---- the list ------------------------------------------------------------- */

static void add(struct native_inbox *in, enum inbox_kind kind, enum inbox_section section, size_t index) {
    if (in->count >= INBOX_ENTRIES) return;
    in->entries[in->count++] = (struct inbox_entry){kind, section, index};
    in->section_count[section]++;
}

static enum inbox_section attention_section(const struct attention_item *item) {
    if (attention_in_seen_group(item)) return INBOX_SEEN;
    if (attention_is_approval(item)) return INBOX_DECISIONS;
    if (attention_is_failure(item)) return INBOX_FAILED;
    if (!strcmp(item->kind, "result")) return INBOX_RESULTS;
    return INBOX_REPAIRS;
}

static void add_attention(struct native_inbox *in, const struct app *app, enum inbox_section section) {
    size_t i;
    for (i = 0; app->attention && i < app->attention->count; i++)
        if (attention_section(&app->attention->items[i]) == section) add(in, INBOX_ATTENTION, section, i);
}

static void wait_key(const struct head *h, char *out, size_t size) {
    snprintf(out, size, "%s %s %s", h->instance, h->waiting_since, h->waiting);
}

/* Where a wait was put away, or SIZE_MAX. */
static size_t wait_put_away(const struct native_inbox *in, const struct head *h) {
    char key[sizeof(in->put_away[0])];
    size_t i;
    wait_key(h, key, sizeof(key));
    for (i = 0; i < INBOX_PUT_AWAY; i++) if (!strcmp(in->put_away[i], key)) return i;
    return SIZE_MAX;
}

void inbox_toggle_wait(struct native_inbox *in, const struct head *h) {
    size_t at = wait_put_away(in, h);
    if (at != SIZE_MAX) { in->put_away[at][0] = '\0'; return; }
    wait_key(h, in->put_away[in->put_away_next], sizeof(in->put_away[0]));
    in->put_away_next = (in->put_away_next + 1U) % INBOX_PUT_AWAY;
}

/* The agents that wait for the user, by section: what they ask is a decision,
 * a finished turn is only the user's turn, and either may be put away. */
static void add_waits(struct native_inbox *in, const struct app *app, enum inbox_section section) {
    size_t i;
    for (i = 0; i < app->model.head_count; i++) {
        const struct head *h = &app->model.heads[i];
        enum inbox_section own;
        if (!head_asks(h) && !head_turn_over(h)) continue;
        own = wait_put_away(in, h) != SIZE_MAX ? INBOX_SEEN : head_asks(h) ? INBOX_DECISIONS : INBOX_AGENTS;
        if (own == section) add(in, INBOX_WAIT, section, i);
    }
}

/* Failed checks are failures and comments wait for a decision, until they were
 * sent or put away. */
static void add_pulls(struct native_inbox *in, const struct app *app, enum inbox_section section) {
    size_t i;
    bool seen;
    for (i = 0; app->pulls && i < app->pulls->count * PULL_GROUPS; i++) {
        enum inbox_section own = i % PULL_GROUPS == PULL_CHECKS ? INBOX_FAILED : INBOX_DECISIONS;
        if (pull_listed(app, i, &seen) && (seen ? INBOX_SEEN : own) == section) add(in, INBOX_PULL, section, i);
    }
}

/* An epic to approve, one with a part that needs help, or one to land. */
static void add_epics(struct native_inbox *in, const struct app *app, enum epic_ask ask, enum inbox_section section) {
    size_t i;
    for (i = 0; !app->fleet && app->epics && i < app->epics->count; i++)
        if (epic_asks(&app->epics->list[i]) == ask) add(in, INBOX_EPIC, section, i);
}

/* Agents that a wake could not start, and wakes that cannot look. */
static void add_wakes(struct native_inbox *in, const struct app *app) {
    size_t i;
    for (i = 0; !app->fleet && app->wakes && i < app->wakes->count; i++) add(in, INBOX_WAKE, INBOX_FAILED, i);
}

/* A head that needs the user because of its terminal: stopped, or a state
 * Hydra cannot read. Heads of a run report through the run. */
static bool agent_listed(const struct app *app, const struct head *h) {
    if (app->fleet || head_remote(h) || head_headless(h)) return false;
    if (head_terminal_gone(h)) return true;
    return !strcmp(display_status(h), "UNAVAILABLE");
}

/* A finding that says the same as an Agents item ("terminal stopped") is
 * folded into that item rather than listed twice. */
static bool recovery_folded(const struct app *app, const struct recovery *r) {
    const struct head *h;
    if (strcmp(r->kind, "dead-session")) return false;
    h = head_for_branch(app, r->label);
    return h && agent_listed(app, h);
}

/* A plan run that finished with its result on a worker head that is still
 * listed: hydra land merges it (L). The workflow head index, or SIZE_MAX. */
static size_t land_worker(const struct app *app, size_t run) {
    const struct workflow_model *m = app->workflows;
    const struct head *listed;
    char branch[TEXT];
    size_t i;
    if (app->fleet || strcmp(m->runs[run].state, "succeeded") || strcmp(m->runs[run].kind, "plan")) return SIZE_MAX;
    if (!run_result_branch(app, run, branch, sizeof(branch))) return SIZE_MAX;
    listed = epic_holds(app, branch) ? NULL : head_for_branch(app, branch);
    if (!listed || head_remote(listed)) return SIZE_MAX;
    for (i = 0; i < m->head_count; i++) if (m->heads[i].run == run && !strcmp(m->heads[i].branch, branch)) return i;
    return SIZE_MAX;
}

/* The fleet helper is missing: only the user can build or install it. */
bool inbox_user_finding(const struct recovery *r) { return !strcmp(r->kind, "fleet-unavailable"); }

static void add_repairs(struct native_inbox *in, struct app *app, enum inbox_section section) {
    size_t i;
    for (i = 0; i < app->model.recovery_count; i++) {
        const struct recovery *r = &app->model.recovery[i];
        if (recovery_folded(app, r) || inbox_user_finding(r) != (section == INBOX_ACTIONS)) continue;
        add(in, INBOX_RECOVERY, section, i);
    }
}

static void add_sources(struct native_inbox *in, struct app *app) {
    size_t i, worker;
    add_waits(in, app, INBOX_DECISIONS);
    add_attention(in, app, INBOX_DECISIONS);
    for (i = 0; i < in->plan_count; i++) add(in, INBOX_PLAN, INBOX_DECISIONS, i);
    for (i = 0; i < in->gate_count; i++) add(in, INBOX_GATE, INBOX_DECISIONS, i);
    add_epics(in, app, EPIC_ASKS_APPROVAL, INBOX_DECISIONS);
    add_pulls(in, app, INBOX_DECISIONS);
    add_attention(in, app, INBOX_FAILED);
    add_epics(in, app, EPIC_ASKS_HELP, INBOX_FAILED);
    add_pulls(in, app, INBOX_FAILED);
    add_wakes(in, app);
    for (i = 0; app->workflows && i < app->workflows->run_count; i++)
        if ((worker = land_worker(app, i)) != SIZE_MAX) add(in, INBOX_LAND, INBOX_RESULTS, worker);
    add_epics(in, app, EPIC_ASKS_LANDING, INBOX_RESULTS);
    add_attention(in, app, INBOX_RESULTS);
    for (i = 0; i < app->model.head_count; i++)
        if (agent_listed(app, &app->model.heads[i])) add(in, INBOX_HEAD, INBOX_AGENTS, i);
    add_waits(in, app, INBOX_AGENTS);
    add_repairs(in, app, INBOX_REPAIRS);
    add_attention(in, app, INBOX_REPAIRS);
    add_repairs(in, app, INBOX_ACTIONS);
    for (i = app->failed_count; i-- > 0;) if (!app->failed[i].dismissed) add(in, INBOX_FAILED_ACTION, INBOX_ACTIONS, i);
    add_attention(in, app, INBOX_SEEN);
    add_waits(in, app, INBOX_SEEN);
    add_pulls(in, app, INBOX_SEEN);
    for (i = app->failed_count; i-- > 0;) if (app->failed[i].dismissed) add(in, INBOX_FAILED_ACTION, INBOX_SEEN, i);
}

/* The rows: each non-empty section under its heading; Seen is one row that
 * opens to show its items. */
static void build_rows(struct native_inbox *in) {
    size_t i;
    int section = -1;
    in->row_count = 0;
    for (i = 0; i < in->count; i++) {
        const struct inbox_entry *e = &in->entries[i];
        if ((int)e->section != section) {
            section = (int)e->section;
            in->rows[in->row_count++] = e->section == INBOX_SEEN ? INBOX_ROW_GROUP : INBOX_ROW_HEADING(e->section);
        }
        if (e->section != INBOX_SEEN || in->seen_open) in->rows[in->row_count++] = i;
    }
}

bool inbox_row_selectable(size_t row) { return row == INBOX_ROW_GROUP || row < INBOX_ENTRIES; }

/* A stable name for an entry, so the selection follows its item across
 * rebuilds: identities for attention, branch and gate, finding, action. */
void inbox_entry_key(const struct app *app, const struct native_inbox *in, size_t row, char *out, size_t size) {
    const struct inbox_entry *e;
    if (row == INBOX_ROW_GROUP) { text_set(out, size, "seen-group"); return; }
    e = &in->entries[row];
    switch (e->kind) {
    case INBOX_ATTENTION: text_set(out, size, "a:%s", app->attention->items[e->index].identity); break;
    case INBOX_GATE: text_set(out, size, "g:%.120s/%s", in->gates[e->index].branch, in->gates[e->index].name); break;
    case INBOX_PLAN: text_set(out, size, "p:%.200s", in->plans[e->index].branch); break;
    case INBOX_HEAD: text_set(out, size, "h:%.200s", app->model.heads[e->index].branch); break;
    case INBOX_WAIT: text_set(out, size, "w:%.200s", app->model.heads[e->index].branch); break;
    case INBOX_PULL: text_set(out, size, "q:%zu:%.200s", e->index % PULL_GROUPS, pull_of_entry(app, e->index)->branch); break;
    case INBOX_EPIC: text_set(out, size, "e:%s:%s", app->epics->list[e->index].id, app->epics->list[e->index].state); break;
    case INBOX_WAKE: text_set(out, size, "v:%s:%s", app->wakes->list[e->index].wake, app->wakes->list[e->index].id); break;
    case INBOX_RECOVERY: text_set(out, size, "r:%.60s:%.200s", app->model.recovery[e->index].kind, app->model.recovery[e->index].label); break;
    case INBOX_LAND: text_set(out, size, "l:%.200s", app->workflows->heads[e->index].branch); break;
    default: text_set(out, size, "f:%lld:%.200s", (long long)app->failed[e->index].at, app->failed[e->index].title); break;
    }
}

/* An item nobody marked seen: attention items carry their marker. */
static bool row_unseen(const struct app *app, const struct native_inbox *in, size_t row) {
    const struct inbox_entry *e;
    if (row >= in->count) return false;
    e = &in->entries[row];
    return e->section != INBOX_SEEN && (e->kind != INBOX_ATTENTION || app->attention->items[e->index].unseen);
}

/* The default selection: the first unseen item, else the first row. */
static void settle_default(struct app *app, struct native_inbox *in) {
    size_t i, first = SIZE_MAX;
    for (i = 0; i < in->row_count; i++) {
        if (!inbox_row_selectable(in->rows[i])) continue;
        if (first == SIZE_MAX) first = i;
        if (row_unseen(app, in, in->rows[i])) { first = i; break; }
    }
    in->selected_row = first == SIZE_MAX ? 0 : first;
    if (first == SIZE_MAX) in->selected[0] = '\0';
    else inbox_entry_key(app, in, in->rows[first], in->selected, sizeof(in->selected));
}

/* The selected row: the item named by the selection, else the row at its
 * old place (the next item takes a vanished one's place), else the first. */
static void settle(struct app *app, struct native_inbox *in) {
    char key[sizeof(in->selected)];
    size_t i, fallback = SIZE_MAX;
    if (!in->chosen) { settle_default(app, in); return; }
    for (i = 0; i < in->row_count; i++) {
        if (!inbox_row_selectable(in->rows[i])) continue;
        if (fallback == SIZE_MAX || i <= in->selected_row) fallback = i;
        inbox_entry_key(app, in, in->rows[i], key, sizeof(key));
        if (in->selected[0] && !strcmp(key, in->selected)) { in->selected_row = i; return; }
    }
    if (fallback == SIZE_MAX) { in->selected_row = 0; in->selected[0] = '\0'; return; }
    for (i = in->selected_row; in->selected[0] && i < in->row_count; i++)
        if (inbox_row_selectable(in->rows[i])) { fallback = i; break; }
    in->selected_row = fallback;
    inbox_entry_key(app, in, in->rows[fallback], in->selected, sizeof(in->selected));
}

static void sync_review(struct app *app) {
    const struct inbox_entry *e = inbox_selected(app);
    struct native_review_identity id;
    if (!e || e->kind != INBOX_ATTENTION || app->view != 9) { native_review_sync(app, NULL, false); return; }
    attention_review_identity(&app->attention->items[e->index], &id);
    native_review_sync(app, &id, app->attention->have_good && !app->attention->stale);
}

void inbox_build(struct app *app) {
    struct native_inbox *in = inbox_of(app);
    if (!in) return;
    in->count = 0;
    memset(in->section_count, 0, sizeof(in->section_count));
    add_sources(in, app);
    build_rows(in);
    settle(app, in);
    sync_review(app);
}

/* Headless fixtures: the exact review of the selected item, read from a
 * framed document file, on the Review page. */
bool native_attention_review_load(struct app *app, const char *path) {
    const struct inbox_entry *e;
    struct native_review_identity id;
    bool loaded;
    inbox_build(app);
    e = inbox_selected(app);
    if (!e || e->kind != INBOX_ATTENTION) return false;
    attention_review_identity(&app->attention->items[e->index], &id);
    loaded = native_review_load(app, &id, path);
    /* A document that is not this item's shows as unavailable on the page. */
    if (native_review_active(app)) {
        app->inbox->page = INBOX_REVIEW;
        if (app->cols < 100) app->inbox->detail_open = true; else app->inbox->focus_detail = true;
    }
    return loaded;
}

const struct inbox_entry *inbox_selected(struct app *app) {
    struct native_inbox *in = app->inbox;
    size_t row;
    if (!in || in->selected_row >= in->row_count) return NULL;
    row = in->rows[in->selected_row];
    return row < in->count ? &in->entries[row] : NULL;
}

void inbox_badge(struct app *app, size_t *count, bool *failure, bool *known) {
    struct native_inbox *in;
    inbox_build(app);
    in = app->inbox;
    *count = in ? in->count - in->section_count[INBOX_SEEN] : 0;
    *failure = in && (in->section_count[INBOX_FAILED] || in->section_count[INBOX_ACTIONS]);
    *known = app->fleet || (app->attention && app->attention->have_good) || attention_no_runs(app);
}
