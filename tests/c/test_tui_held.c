/* What the user was asked about, or wrote, holds while the model is replaced
 * under an open dialog, a list changes or a command is refused. Functions
 * stand in for the dialogs, which change the model as a refresh would, and
 * for the hydra commands, which they write down. */
#define _XOPEN_SOURCE 700
#include "../../src/tui/internal.h"
#include "../../src/tui/actions.h"
#include "../../src/tui/observations.h"
#include "../../src/tui/plan_view.h"
#include "../../src/tui/run_text.h"
#include "../../src/tui/setup.h"
#include "../../src/tui/terminals.h"
#include "../../src/tui/work.h"
#include "../../src/tui/hosts.h"
#include "../../src/tui/setup_flow.h"

static bool confirm_in(struct app *app, const char *title, const char *body, const char *accept, bool destructive);
static int form_in(struct app *app, const char *title, const char *body, struct kt_field *fields, size_t count);
static int prompt_in(struct app *app, const char *prompt, char *buffer, size_t size);
static int run_in(struct app *app, char *const argv[], char *out, size_t size, long budget_ms);
#define dialog_confirm confirm_in
#define dialog_form_body form_in
#define prompt_text prompt_in
#define run_captured run_in
#include "../../src/tui/actions.c"
#include "../../src/tui/inbox.c"
#include "../../src/tui/inbox_repairs.c"
#include "../../src/tui/commands.c"
#include "../../src/tui/task_start.c"
#include "../../src/tui/plan_decide.c"
#undef dialog_confirm
#undef dialog_form_body
#undef prompt_text
#undef run_captured

static int failures;
static void check(bool ok, const char *name) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}

/* The commands that ran, one a line; what the next one ends with; what the
 * dialog changes; and what the user types into each field of a form. */
static char record[32768], shown[16384], found[4][4096];
static const char *typed[4];
static int ends;
static void (*meanwhile)(struct app *app);

static int run_in(struct app *app, char *const argv[], char *out, size_t size, long budget_ms) {
    size_t i;
    (void)app; (void)budget_ms;
    for (i = 1; argv[i]; i++) text_append(record, sizeof(record), "%s%s", argv[i], argv[i + 1U] ? " " : "\n");
    copy_text(out, size, !strcmp(argv[1], "agent") ? "claude yes\n" : !strcmp(argv[1], "gc") ? "removed-orphan\t/x\n" : "said no");
    return !strcmp(argv[1], "agent") || !strcmp(argv[1], "init") ? 0 : ends;
}
static bool confirm_in(struct app *app, const char *title, const char *body, const char *accept, bool destructive) {
    (void)title; (void)accept; (void)destructive;
    copy_text(shown, sizeof(shown), body);
    if (meanwhile) meanwhile(app);
    return true;
}
static int prompt_in(struct app *app, const char *prompt, char *buffer, size_t size) {
    (void)prompt;
    if (meanwhile) meanwhile(app);
    copy_text(buffer, size, "other");
    return 0;
}
static int form_in(struct app *app, const char *title, const char *body, struct kt_field *fields, size_t count) {
    size_t i;
    (void)title; (void)body;
    for (i = 0; i < count && i < 4U; i++) {
        found[i][0] = '\0';
        if (fields[i].kind != KT_FIELD_TEXT) continue;
        copy_text(found[i], sizeof(found[i]), kt_textinput_value(fields[i].input));
        if (typed[i]) copy_text(fields[i].input->buffer, fields[i].input->capacity, typed[i]);
    }
    if (meanwhile) meanwhile(app);
    return 0;
}

static bool ran(const char *command) {
    bool there = strstr(record, command) != NULL;
    record[0] = '\0';
    return there;
}

static struct app *open_app(void) {
    struct app *app = calloc(1U, sizeof(*app));
    if (!app) exit(2);
    app->hydra = "/nonexistent/hydra"; app->cols = 120; app->rows = 40; app->view = 7; app->no_color = true;
    record[0] = shown[0] = '\0'; meanwhile = NULL; ends = 0;
    memset(typed, 0, sizeof(typed));
    return app;
}

static void close_app(struct app *app) {
    native_workspace_destroy(app); native_terminals_destroy(app); native_observations_destroy(app);
    native_plan_destroy(app); hosts_destroy(app); inbox_destroy(app); native_setup_destroy(app);
    free(app->workflows); frame_free(app); free(app);
}

/* ---- dialogs ---------------------------------------------------------------- */

static void remote_head(struct app *app, size_t at, const char *branch, const char *instance) {
    struct head *h = &app->model.heads[at];
    memset(h, 0, sizeof(*h));
    snprintf(h->branch, sizeof(h->branch), "builder/%s", branch);
    copy_text(h->remote_branch, sizeof(h->remote_branch), branch);
    copy_text(h->remote_host, sizeof(h->remote_host), "builder");
    copy_text(h->remote_project, sizeof(h->remote_project), "/work");
    copy_text(h->instance, sizeof(h->instance), instance);
}
static void first_gone(struct app *app) { app->model.heads[0] = app->model.heads[1]; app->model.head_count = 1U; }
static void first_restarted(struct app *app) { remote_head(app, 0, "one", "i9"); }
static void swapped(struct app *app) { remote_head(app, 0, "two", "i2"); remote_head(app, 1, "one", "i1"); }

static struct app *open_remote(void) {
    struct app *app = open_app();
    struct host_observation *host = &app->model.hosts[0];
    copy_text(host->name, sizeof(host->name), "builder"); copy_text(host->state, sizeof(host->state), "responded");
    copy_text(host->connection, sizeof(host->connection), "reachable"); copy_text(host->freshness, sizeof(host->freshness), "fresh");
    app->model.host_count = 1U;
    remote_head(app, 0, "one", "i1"); remote_head(app, 1, "two", "i2");
    app->model.head_count = 2U;
    return app;
}

static void test_interrupt(void) {
    static void (*const changes[])(struct app *) = {first_gone, first_restarted};
    struct app *app;
    size_t i;
    for (i = 0; i < 2U; i++) {
        app = open_remote();
        meanwhile = changes[i];
        fleet_action(app);
        check(strstr(shown, "Interrupt one on builder?") && !record[0] && strstr(app->notice, "nothing was sent"),
              i ? "nor is one that restarted" : "no other head is interrupted when the one asked about is gone");
        close_app(app);
    }
    app = open_remote();
    meanwhile = swapped;
    fleet_action(app);
    check(ran("fleet cancel builder --project /work --instance i1 -- one\n"), "a head that moved in the list is the one interrupted");
    close_app(app);
}

static void other_finding(struct app *app) {
    copy_text(app->model.recovery[0].source, sizeof(app->model.recovery[0].source), "/trees/other");
}
static void other_head(struct app *app) { copy_text(app->model.heads[0].branch, TEXT, "another"); }

static void test_removal(void) {
    struct app *app = open_app();
    struct recovery *r = &app->model.recovery[0];
    copy_text(r->kind, sizeof(r->kind), "orphan-worktree"); copy_text(r->label, sizeof(r->label), "tree");
    copy_text(r->source, sizeof(r->source), "/trees/asked");
    app->model.recovery_count = 1U;
    meanwhile = other_finding;
    recovery_remove_action(app, 0);
    check(ran("--path /trees/asked\n"), "the worktree in the question is the one removed");
    close_app(app);
}

static void test_palette_compare(void) {
    struct app *app = open_app();
    struct palette_command chosen;
    memset(&chosen, 0, sizeof(chosen));
    chosen.command = "collision"; chosen.scope = ACTION_COMPARE;
    copy_text(app->model.heads[0].branch, TEXT, "asked"); app->model.head_count = 1U;
    meanwhile = other_head;
    palette_command(app, &chosen);
    check(ran("collision asked other\n"), "a command keeps the head it was chosen for");
    close_app(app);
}

/* ---- text ------------------------------------------------------------------- */

static void test_task_text(void) {
    struct app *app = open_app();
    typed[0] = "fix login"; typed[2] = "the session must survive";
    ends = 1;
    new_task_action(app);
    check(ran("spawn fix-login") && strstr(app->result_text, "said no") && strstr(app->result_text, "are kept"), "a task that does not start says the text is kept");
    typed[0] = "fix login 2"; typed[2] = NULL;
    ends = 0;
    new_task_action(app);
    check(!strcmp(found[0], "fix login") && !strcmp(found[2], "the session must survive") && ran("spawn fix-login-2"), "and the form opens with it");
    typed[0] = "third";
    new_task_action(app);
    check(!found[0][0] && !found[2][0], "a task that started leaves an empty form");
    close_app(app);
}

static void next_revision(struct app *app) { app->plan->revision++; }

static void test_feedback_text(void) {
    struct app *app = open_app();
    app->plan = calloc(1U, sizeof(*app->plan));
    if (!app->plan) exit(2);
    app->plan->job.fd = app->plan->launch_job.fd = -1;
    app->plan->revision = 1U; app->plan->state = PLAN_READY;
    copy_text(app->plan->proposal_head, sizeof(app->plan->proposal_head), "planner");
    typed[0] = "split the last step";
    meanwhile = next_revision;
    native_plan_request_changes(app);
    check(!record[0] && strstr(app->notice, "F still has your text"), "feedback on a revision that changed is not sent");
    typed[0] = NULL; meanwhile = NULL;
    native_plan_request_changes(app);
    check(!strcmp(found[0], "split the last step") && ran("--return split the last step\n") && !app->written.feedback[0], "and is in the form for the next one");
    copy_text(app->written.feedback, sizeof(app->written.feedback), "x"); copy_text(app->written.feedback_for, TEXT, "another");
    app->plan->state = PLAN_READY;
    native_plan_request_changes(app);
    check(!found[0][0], "feedback for one agent is not offered for another");
    close_app(app);
}

/* ---- selection -------------------------------------------------------------- */

static bool selected(const struct app *app, const char *name) {
    struct host_row row;
    return hosts_selected_row(app, &row) && row.kind == HOST_ROW_HOST && !strcmp(app->model.hosts[row.index].name, name);
}

static void test_hosts(void) {
    static const char *const names[] = {"beta", "gamma", "alpha"};
    struct app *app = open_app();
    size_t i;
    if (!hosts_state(app)) exit(2);
    for (i = 0; i < 2U; i++) copy_text(app->model.hosts[i].name, 128, names[i]);
    app->model.host_count = 2U; app->view = 6;
    (void)hosts_perform(app, KEY_HOSTS_DOWN); (void)hosts_perform(app, KEY_HOSTS_DOWN);
    check(selected(app, "gamma"), "a host is selected");
    copy_text(app->model.hosts[2].name, 128, "gamma"); copy_text(app->model.hosts[1].name, 128, "beta"); copy_text(app->model.hosts[0].name, 128, "alpha");
    app->model.host_count = 3U;
    (void)hosts_perform(app, KEY_HOSTS_PANE);
    check(selected(app, "gamma"), "it stays selected when a host is listed above it");
    (void)hosts_perform(app, KEY_HOSTS_UP);
    check(selected(app, "beta"), "and the arrows go on from there");
    close_app(app);
}

#define A "aaaaaaaaaaaaaaaaaaaa"
#define B "bbbbbbbbbbbbbbbbbbbb"
static const char runs[] = "HYDRA_WORKFLOW_TUI\t2\n"
    "W\trun_" A "\tplan-of-a\tstale\tplan\tplan-a\thead_" A "\t2026-09-26T10:21:03Z\t1790417000\tabc\n"
    "N\trun_" A "\tcheck\tcheck\trunning\t1\t-\tverify\t-\t-\t1\t-\n"
    "W\trun_" B "\tplan-of-b\trunning\tplan\tplan-b\thead_" B "\t2026-09-26T10:21:03Z\t1790417000\tabc\n"
    "N\trun_" B "\tcheck\tcheck\trunning\t1\t-\tverify\t-\t-\t1\t-\n";

static void test_runs(void) {
    struct app *app = open_app();
    FILE *stream = tmpfile();
    const char *run;
    char text[64];
    size_t i;
    for (i = 0; i < 2U; i++) {
        snprintf(app->model.heads[i].branch, TEXT, "plan-%c", (int)('a' + i));
        snprintf(app->model.heads[i].head_id, sizeof(app->model.heads[i].head_id), "head_%s", i ? B : A);
    }
    app->model.head_count = 2U;
    check(stream && fputs(runs, stream) >= 0 && !fseek(stream, 0, SEEK_SET) && !accept_workflows(app, stream), "two runs are read");
    if (!app->workflows) { close_app(app); return; }
    check(!strcmp(app->workflows->nodes[0].state, "interrupted") && !strcmp(app->workflows->nodes[1].state, "running"),
          "a step of a run whose owner is gone is not under way");
    step_duration_text(&app->workflows->nodes[0], text, sizeof(text));
    check(!strcmp(text, "-"), "and its clock does not go on");
    if (!(app->plan = calloc(1U, sizeof(*app->plan)))) exit(2);
    app->plan->job.fd = app->plan->launch_job.fd = -1;
    copy_text(app->plan->launched_run, sizeof(app->plan->launched_run), "run_" A);
    copy_text(app->plan->proposal_head, sizeof(app->plan->proposal_head), "plan-a");
    app->selected = 1U;
    run = work_plan_run(app);
    check(run && !strcmp(run, "run_" B), "a head's plan keys act on its own run");
    app->selected = 0U;
    run = work_plan_run(app);
    check(run && !strcmp(run, "run_" A), "and those of the plan's head on the run launched here");
    close_app(app);
}

int main(void) {
    test_interrupt(); test_removal(); test_palette_compare();
    test_task_text(); test_feedback_text();
    test_hosts(); test_runs();
    return failures ? 1 : 0;
}
