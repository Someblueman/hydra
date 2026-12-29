#include "internal.h"
#include "hosts.h"
#include "remote_view.h"
#include "setup.h"
#include "work.h"
#include "pane.h"
/* The detail beside the Hosts list: This machine, one observed host with the
 * work on it, a setup, or what adding a host does. Each ends with what one
 * can do there, as rows to click. */

static void detail_rule(struct app *app, const struct pane *p, const char *title, const char *note) {
    pane_rule_styled(&app->frame, (struct kt_rect){p->x, p->y, p->width + 1, 1}, title, p->focused);
    pane_note(app, p, note);
}

static void blank(struct app *app) { if (app->line < app->limit) app->line++; }

/* What one can do with the selected row, each with its key. */
static void actions(struct app *app, const enum key_action *action, const char *const *words, size_t count) {
    int widest = 1;
    size_t i;
    char key[32];
    for (i = 0; i < count; i++)
        if (key_text(app, action[i], key, sizeof(key)) && kt_text_width(key) > widest) widest = kt_text_width(key);
    blank(app);
    for (i = 0; i < count; i++) choice_row(app, action[i], words[i], widest);
}

static void work_section(struct app *app, const char *title, size_t count) {
    char text[24];
    if (app->line + 2 >= app->limit) return;
    blank(app);
    snprintf(text, sizeof(text), "%zu", count);
    kt_text(&app->frame, (struct kt_rect){app->content_x, app->line, app->content_width, 1}, title, KT_STRONG);
    kt_text(&app->frame, (struct kt_rect){app->content_x + kt_text_width(title) + 1, app->line, 8, 1}, text, KT_FAINT);
    app->line++;
}

/* A sign, a name and its state at the right edge. */
static void entry(struct app *app, const char *sign, struct kt_style tone, const char *name, const char *state) {
    int x = app->content_x, width = app->content_width, note = kt_text_width(state);
    if (app->line >= app->limit) return;
    kt_text(&app->frame, (struct kt_rect){x, app->line, 1, 1}, sign, tone);
    kt_text_aligned(&app->frame, (struct kt_rect){x + 2, app->line, width - note - 4, 1}, name, KT_ALIGN_LEFT, KT_BASE);
    kt_text_aligned(&app->frame, (struct kt_rect){x + width - note, app->line, note, 1}, state, KT_ALIGN_LEFT, KT_MUTED);
    app->line++;
}

/* ---- this machine ------------------------------------------------------------ */

static void reading(struct app *app, const char *label, const char *value, bool read) {
    char text[96];
    snprintf(text, sizeof(text), "%s reading%s", glyph(app, "\xe2\x97\x8c", "."), glyph(app, "\xe2\x80\xa6", "..."));
    labelled(app, label, value[0] ? value : read ? "unknown" : text, value[0] ? KT_BASE : KT_MUTED);
}

static void machine_heads(struct app *app) {
    size_t heads, running, gone;
    char text[160];
    hosts_machine_heads(app, &heads, &running, &gone);
    if (!heads) copy_text(text, sizeof(text), "none yet");
    else snprintf(text, sizeof(text), "%zu head%s%s%zu running", heads, heads == 1 ? "" : "s", dot(app), running);
    if (gone) text_append(text, sizeof(text), "%s%zu terminal%s gone", dot(app), gone, gone == 1 ? "" : "s");
    labelled(app, "Heads", text, KT_BASE);
}

/* The agent name column: as wide as the longest name, from 8 columns up to
 * a third of the pane; a longer name is cut with an ellipsis. Two columns
 * always separate it from the state. */
static int agent_name_width(const struct app *app, const struct hosts_machine *m) {
    int widest = 8, most = app->content_width / 3;
    size_t i;
    for (i = 0; i < m->agent_count; i++) {
        int width = kt_text_width(m->agents[i].name);
        if (width > widest) widest = width;
    }
    if (most < 8) most = 8;
    return widest < most ? widest : most;
}

static void machine_agents(struct app *app, const struct hosts_machine *m) {
    size_t i;
    int width = agent_name_width(app, m);
    style(app, TONE_STRONG); linef(app, "Agents"); style(app, TONE_BASE);
    if (!m->agents_read) { reading(app, "", "", m->read); return; }
    for (i = 0; i < m->agent_count && app->line < app->limit; i++) {
        char state[64], name[96];
        snprintf(state, sizeof(state), "%s %s", m->agents[i].available ? glyph(app, "\xe2\x97\x8f", "*") : glyph(app, "\xe2\x97\x8b", "-"),
                 m->agents[i].available ? "on PATH" : "not found on PATH");
        fit_text(app, m->agents[i].name, (size_t)width, name, sizeof(name));
        column(app, 1, width, KT_BASE, name);
        column(app, width + 3, app->content_width - width - 3, m->agents[i].available ? KT_SUCCESS : KT_MUTED, state);
        app->line++;
    }
    if (!m->agent_count) linef(app, " no agent profiles");
}

/* The agents in two labelled rows, for a pane too short to list them one
 * per row: those found, then those not found, each by name. */
static void machine_agents_line(struct app *app, const struct hosts_machine *m) {
    char found[TEXT] = "", missing[TEXT] = "";
    size_t i;
    for (i = 0; i < m->agent_count; i++) {
        char *text = m->agents[i].available ? found : missing;
        text_append(text, TEXT, "%s%s", text[0] ? ", " : "", m->agents[i].name);
    }
    if (found[0]) {
        char line[TEXT + 32];
        snprintf(line, sizeof(line), "%s %s on PATH", glyph(app, "\xe2\x97\x8f", "*"), found);
        labelled(app, "Agents", line, KT_SUCCESS);
    } else labelled(app, "Agents", "none on PATH", KT_MUTED);
    if (missing[0]) {
        char line[TEXT + 32];
        snprintf(line, sizeof(line), "%s not found on PATH: %s", glyph(app, "\xe2\x97\x8b", "-"), missing);
        labelled(app, "", line, KT_MUTED);
    }
}

static const char remote_about[] =
    "Hydra can run agents on other machines over SSH, for example a build box with more cores or a "
    "machine that already has the right toolchain, when a task needs more than this machine offers. Adding a "
    "host checks its SSH host key and requirements, installs a matching Hydra there and helps you install "
    "and sign in to agents. Nothing changes on the remote until you approve it.";

/* The rows prose takes at the content width; nothing is drawn. */
static int prose_rows(struct app *app, const char *text) {
    size_t start = (size_t)1 << 20, skip = start;
    paragraph_skip(app, text, KT_BASE, &skip);
    return (int)(start - skip);
}

/* Whether the agent list must shrink to two rows so that what is below it
 * stays in view: the heads, tmux and Hydra rows, the agents, the choices and
 * the blank rows between. */
static bool agents_compact(struct app *app, const struct hosts_machine *m, bool alone) {
    int listed = m->agents_read && m->agent_count ? (int)m->agent_count : 1;
    int full = 3 + 2 + listed + 3 + (alone ? 1 + prose_rows(app, remote_about) : 0);
    return m->agents_read && m->agent_count > 1 && full > app->limit - app->line;
}

/* With no other machine yet, what one is for. */
static void machine_detail(struct app *app, const struct pane *p) {
    static const enum key_action action[] = {KEY_HOSTS_OPEN, KEY_HOSTS_ADD};
    static const char *const words[] = {"Show its work", "Add a host"};
    const struct hosts_machine *m = &app->hosts->machine;
    bool alone = !app->model.host_count, compact;
    detail_rule(app, p, "This machine", "");
    pane_content(app, p);
    compact = agents_compact(app, m, alone);
    machine_heads(app);
    reading(app, "tmux", m->tmux, m->read);
    reading(app, "Hydra", m->hydra, m->read);
    /* Two labelled agent rows sit under the version rows they continue. */
    if (compact) machine_agents_line(app, m);
    else { blank(app); machine_agents(app, m); }
    actions(app, action, words, 2);
    if (alone) { blank(app); paragraph(app, remote_about, KT_MUTED); }
}

/* ---- a host -------------------------------------------------------------------- */

static void host_heads(struct app *app, const char *name) {
    size_t i, count = 0;
    for (i = 0; i < app->model.head_count; i++) count += !strcmp(app->model.heads[i].remote_host, name);
    if (!count) return;
    work_section(app, "Heads", count);
    for (i = 0; i < app->model.head_count; i++) {
        const struct head *h = &app->model.heads[i];
        struct kt_style tone;
        const char *sign;
        if (strcmp(h->remote_host, name)) continue;
        sign = work_head_glyph(app, h, &tone);
        entry(app, sign, tone, h->remote_branch[0] ? h->remote_branch : h->branch, remote_head_status(app, h));
    }
}

static bool said(const char *text) { return text[0] && strcmp(text, "-") != 0 && strcmp(text, "none") != 0; }

/* What a task waits for, in the words its host sent ("waits for approval:
 * Review the plan"), or else what its host says comes next. */
static void task_wait(struct app *app, const struct task_observation *task) {
    char text[TEXT * 2];
    bool waits = said(task->waiting_reason);
    if (waits) snprintf(text, sizeof(text), "waits for %s%s%s", task->waiting_reason, said(task->waiting_detail) ? ": " : "",
                        said(task->waiting_detail) ? task->waiting_detail : "");
    else if (said(task->next_action)) snprintf(text, sizeof(text), "next: %s", task->next_action);
    else return;
    if (app->line >= app->limit) return;
    kt_text_aligned(&app->frame, (struct kt_rect){app->content_x + 2, app->line, app->content_width - 2, 1}, text, KT_ALIGN_LEFT,
                    waits ? KT_WARNING : KT_MUTED);
    app->line++;
}

static void host_tasks(struct app *app, const char *name) {
    size_t i, count = 0;
    for (i = 0; i < app->model.task_count; i++) count += !strcmp(app->model.tasks[i].host, name);
    if (!count) return;
    work_section(app, "Tasks", count);
    for (i = 0; i < app->model.task_count; i++) {
        const struct task_observation *task = &app->model.tasks[i];
        struct kt_style tone;
        const char *sign;
        if (strcmp(task->host, name)) continue;
        sign = work_task_glyph(app, task, &tone);
        entry(app, sign, tone, task->task_id, task_status(app, task));
        task_wait(app, task);
    }
}

/* An answering host with no work yet: the one command that starts a head there. */
static void host_start(struct app *app, const struct host_observation *host) {
    char text[TEXT + 96];
    blank(app);
    paragraph(app, HOST_START_TEXT, KT_BASE);
    host_start_command(host->name, text, sizeof(text));
    paragraph(app, text, KT_STRONG);
}

/* Whether the host can be reached and how much what is shown is worth. */
static const char *host_headline_format(const struct app *app, const struct host_observation *host, bool old) {
    if (!host_answering(host)) return "%s %s does not answer";
    if (!old) return "%s %s is connected";
    return app->remote_stale || !strcmp(host->freshness, "stale") ? "%s What is known of %s is old" : "%s %s answered at an unknown time";
}

static void host_headline(struct app *app, const struct host_observation *host, bool old) {
    char text[TEXT + 96];
    bool good = host_answering(host) && !old;
    snprintf(text, sizeof(text), host_headline_format(app, host, old), good ? glyph(app, "\xe2\x97\x8f", "*") : glyph(app, "\xe2\x96\xb2", "!"),
             host->name);
    paragraph(app, text, KT_STRONG);
    if (app->line > app->limit) return;
    kt_restyle(&app->frame, (struct kt_rect){app->content_x, app->line - 1, 1, 1}, good ? KT_SUCCESS : KT_WARNING);
}

static void host_facts(struct app *app, const struct host_observation *host, bool old) {
    char state[TEXT + 128], work[96], seen[64];
    host_state_text(app, host, state, sizeof(state));
    labelled(app, "Status", state, old || !host_answering(host) ? KT_WARNING : KT_BASE);
    if (host_answering(host) || host->retained) {
        snprintf(work, sizeof(work), "%u head%s%s%u task%s%s", host->heads, host->heads == 1 ? "" : "s", dot(app), host->tasks,
                 host->tasks == 1 ? "" : "s", host->retained ? ", from the last answer" : "");
        labelled(app, "Work", work, KT_BASE);
    }
    epoch_age_text(host->last_confirmed, seen, sizeof(seen));
    if (seen[0] && strcmp(seen, "-")) labelled(app, "Confirmed", seen, KT_BASE);
}

static void host_detail(struct app *app, const struct pane *p, const struct host_observation *host) {
    static const enum key_action action[] = {KEY_HOSTS_OPEN, KEY_HOSTS_RETRY};
    static const char *const words[] = {"Show its work", "Ask it again now"};
    bool answers = host_answering(host), old = app->remote_stale || strcmp(host->freshness, "fresh");
    detail_rule(app, p, host->name, answers ? "connected" : "disconnected");
    pane_content(app, p);
    host_headline(app, host, old);
    blank(app);
    host_facts(app, host, old);
    actions(app, action, words, 2);
    host_heads(app, host->name);
    host_tasks(app, host->name);
    if (answers && !host->heads && !host->tasks) host_start(app, host);
}

/* ---- a setup and a new host ------------------------------------------------------- */

/* A finished setup whose host runs another Hydra: Enter shows the upgrade plan. */
static void upgrade_detail(struct app *app, const char *state) {
    style(app, TONE_WARNING); linef(app, "%s", state); style(app, TONE_BASE);
    blank(app);
    paragraph(app, "Enter shows the upgrade plan: a new pinned install beside the old one, which stays; after a handshake "
              "the host switches to it. You approve it first.", KT_BASE);
}

static void setup_detail(struct app *app, const struct pane *p, const struct host_row *row) {
    static const enum key_action action[] = {KEY_HOSTS_OPEN, KEY_HOSTS_EDIT, KEY_HOSTS_REMOVE};
    static const char *const words[] = {"Continue the setup", "Change where it connects", "Remove its record"};
    const struct setup_record *r = &app->setup->records[row->index];
    char name[160], state[200];
    setup_row_text(app, row, name, sizeof(name), state, sizeof(state));
    detail_rule(app, p, name, r->destination);
    pane_content(app, p);
    if (r->upgrade) { upgrade_detail(app, state); return; }
    paragraph(app, state, KT_STRONG);
    blank(app);
    if (r->complete) {
        /* Published, not observed yet: the next remote observation lists it. */
        paragraph(app, "This host is set up. It moves to Observed when it first answers Hydra; Enter shows what setup did "
                  "and then its work in Work.", KT_BASE);
        return;
    }
    paragraph(app, "This host is not in the fleet yet. You approve every change on it first.", KT_BASE);
    actions(app, action, words, 3);
}

static void add_detail(struct app *app, const struct pane *p) {
    static const enum key_action action[] = {KEY_HOSTS_ADD};
    static const char *const words[] = {"Add a host"};
    detail_rule(app, p, "Add a host", "");
    pane_content(app, p);
    paragraph(app, remote_about, KT_BASE);
    actions(app, action, words, 1);
}

static void flow_detail(struct app *app, const struct pane *p) {
    const struct native_setup *s = app->setup;
    detail_rule(app, p, s->name, s->current->destination[0] ? s->current->destination : s->destination);
    pane_content(app, p);
    native_setup_render(app);
}

void hosts_detail_draw(struct app *app, const struct pane *p, const struct host_row *row, bool setup_open) {
    if (setup_open) { flow_detail(app, p); return; }
    switch (row->kind) {
    case HOST_ROW_MACHINE: machine_detail(app, p); break;
    case HOST_ROW_HOST: host_detail(app, p, &app->model.hosts[row->index]); break;
    case HOST_ROW_SETUP: setup_detail(app, p, row); break;
    default: add_detail(app, p); break;
    }
}
