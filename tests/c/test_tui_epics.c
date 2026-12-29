/* Epics in the control centre: reading hydra epic --tui-data, Work's Epic page
 * with its graph, what Inbox lists, and the actions with their confirmations
 * (src/tui/epics.c, src/tui/epic_page.c). A function stands in for the hydra
 * commands an action runs, and writes them down. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "../../src/tui/internal.h"
#include "../../src/tui/actions.h"
#include "../../src/tui/loop.h"
#include "../../src/tui/observations.h"
#include "../../src/tui/terminals.h"
#include "../../src/tui/transcript.h"
#include "../../src/tui/work.h"
#include "../../src/tui/attention.h"
#include "../../src/tui/inbox.h"
#include "../../src/kettle/testing.h"

static int stand_in(struct app *app, char *const argv[], char *out, size_t size, long budget_ms);
#define run_captured stand_in
#include "../../src/tui/epics.c"
#undef run_captured

static int failures;
static void check(bool ok, const char *name) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}

struct fixture { struct app *app; struct kt_test *test; };

#define DIGEST "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

/* The commands that ran since the last look, one a line. */
static char record[1024];
static int stand_in(struct app *app, char *const argv[], char *out, size_t size, long budget_ms) {
    size_t i;
    (void)app; (void)budget_ms;
    for (i = 1; argv[i]; i++) text_append(record, sizeof(record), "%s%s", argv[i], argv[i + 1U] ? " " : "\n");
    if (out) copy_text(out, size, !strcmp(argv[2], "show") ? "The plans\n\nAutomation passes --accept " DIGEST "\n" : "Done\n");
    return 0;
}

static bool ran(const char *command) {
    bool found = strstr(record, command) != NULL;
    record[0] = '\0';
    return found;
}

static bool open_app(struct fixture *f, int columns, int rows, bool ascii) {
    static const char *const heads[] = {"architect", "notes-epic", "notes-search-plan"};
    struct kt_options options;
    size_t i;
    f->test = NULL;
    f->app = calloc(1U, sizeof(*f->app));
    if (!f->app) return false;
    f->app->hydra = "/nonexistent/hydra";
    f->app->cols = columns; f->app->rows = rows; f->app->no_color = true; f->app->ascii = ascii; f->app->view = 7;
    tui_options(f->app, &options);
    f->test = kt_test_new(&tui_app, f->app, columns, rows, &options);
    if (!f->test) return false;
    f->app->program = kt_test_program(f->test);
    for (i = 0; i < 3U; i++) {
        struct head *h = &f->app->model.heads[f->app->model.head_count++];
        copy_text(h->branch, TEXT, heads[i]);
        snprintf(h->head_id, sizeof(h->head_id), "head_%zu", i);
    }
    return true;
}

static void close_app(struct fixture *f) {
    struct app *app = f->app;
    kt_test_free(f->test);
    app->program = NULL; app->cmds = NULL;
    native_workspace_destroy(app);
    native_terminals_destroy(app);
    native_observations_destroy(app);
    native_attention_destroy(app);
    transcript_free(app->transcript);
    frame_free(app);
    free(app);
}

static bool accept_text(struct app *app, const char *text) {
    FILE *in = tmpfile();
    bool ok = in && fputs(text, in) >= 0;
    if (ok) { rewind(in); ok = epics_accept(app, in); }
    if (in) fclose(in);
    return ok;
}

/* The epic notes: store and ui start it, search and sync need store, whole
 * needs the rest. */
static bool set_epic(struct app *app, const char *state, const char *sync, const char *search) {
    char text[2048];
    snprintf(text, sizeof(text), "HYDRA_EPICS\t1\nE\tnotes\t%s\t2\t5\tarchitect\t%s\tA notes app with search\n"
             "P\tstore\tdone\t-\t-\trun_1\tnotes-store\tstudio\tdone\nP\tui\tdone\t-\t-\trun_2\tnotes-ui\t-\tdone\n"
             "P\tsync\t%s\tstore\t-\trun_3\tnotes-sync\t-\tlook at sync\nP\tsearch\t%s\tstore\tnotes-search-plan\t-\t-\t-\tplan it with its agent\n"
             "P\twhole\twaiting\tui,sync,search\t-\t-\t-\tany\twaits for sync\nEND\n",
             state, !strcmp(state, "proposed") ? "-" : "notes-epic", sync, search);
    return accept_text(app, text);
}

static void show(struct fixture *f, size_t head) {
    f->app->selected = head;
    work_focus_page(f->app, WORK_EPIC);
    kt_test_send(f->test, &(struct kt_msg){.type = KT_MSG_RESUME});
    kt_test_advance(f->test, 200U);
}

/* ---- reading ------------------------------------------------------------------ */

static void test_reading(void) {
    struct fixture f;
    const struct epic_view *e;
    bool ok = open_app(&f, 150, 46, false) && set_epic(f.app, "running", "failed", "planning");
    check(ok && f.app->epics->count == 1U && f.app->epics->list[0].count == 5U, "an answer is read");
    if (!ok) return;
    e = &f.app->epics->list[0];
    check(e->done == 2U && !strcmp(e->part[4].needs, "ui,sync,search") && !e->part[0].needs[0], "with what each part needs");
    check(!accept_text(f.app, "HYDRA_EPICS\t1\nE\tother\trunning\t0\t1\t-\t-\tx\n") && !accept_text(f.app, "HYDRA_EPICS\t2\nEND\n") &&
          !accept_text(f.app, "HYDRA_EPICS\t1\nP\tstray\tdone\t-\t-\t-\t-\t-\tx\nEND\n") && !strcmp(f.app->epics->list[0].id, "notes"),
          "one that is cut off or not understood leaves the last in place");
    check(epic_of_branch(f.app, "architect") == &f.app->epics->list[0] && epic_of_branch(f.app, "notes-search-plan") && epic_of_branch(f.app, "notes-sync") &&
          !epic_of_branch(f.app, "main"), "the heads of an epic lead to it");
    check(epic_holds(f.app, "notes-ui") && !epic_holds(f.app, "notes-epic"), "the result of a part belongs to the epic");
    check(accept_text(f.app, "HYDRA_EPICS\t1\nEND\n") && !f.app->epics->count, "a project whose epics are gone shows none");
    close_app(&f);
}

/* A head that proposed many epics, all of which are kept apart. */
static void test_several(void) {
    struct fixture f;
    char text[8192] = "HYDRA_EPICS\t1\n";
    size_t i;
    bool ok = open_app(&f, 150, 46, false);
    for (i = 0; i < 40U; i++)
        text_append(text, sizeof(text), "E\te%zu\tproposed\t0\t1\tarchitect\t-\tGoal\nP\tp%zu\tready\t-\t-\t-\t-\t-\tcan start\n", i, i);
    text_append(text, sizeof(text), "END\n");
    ok = ok && accept_text(f.app, text) && f.app->epics->count == 40U;
    check(ok && f.app->epics->list[39].count == 1U && !strcmp(f.app->epics->list[39].part[0].id, "p39"), "forty epics keep their own parts");
    if (!ok) return;
    check(!strcmp(epic_of_branch(f.app, "architect")->id, "e39"), "the head that proposed them shows the latest");
    inbox_build(f.app);
    copy_text(f.app->inbox->selected, sizeof(f.app->inbox->selected), "e:e3:proposed");
    f.app->inbox->chosen = true;
    inbox_build(f.app);
    (void)inbox_perform(f.app, KEY_INBOX_GOTO);
    check(epic_selected(f.app) && !strcmp(epic_selected(f.app)->id, "e3"), "one opened from Inbox is the one shown and approved");
    close_app(&f);
}

/* ---- the page ------------------------------------------------------------------- */

static void test_page(void) {
    struct fixture f;
    bool ok = open_app(&f, 150, 46, false) && set_epic(f.app, "running", "failed", "planning");
    if (!ok) { check(false, "the page opens"); return; }
    show(&f, 1U);
    check(work_focused_page(f.app) == WORK_EPIC && kt_test_contains(f.test, "notes") && kt_test_contains(f.test, "2 of 5 done") &&
          kt_test_contains(f.test, "needs you"), "the page says how far the epic is");
    check(kt_test_contains(f.test, "being planned") && kt_test_contains(f.test, "\xe2\x94\xac") && kt_test_contains(f.test, "Needed by"), "and draws the graph of its parts");
    check(epic_part_shown(f.app, &f.app->epics->list[0]) == 2U && kt_test_contains(f.test, "look at sync"), "it opens on the part that failed");
    kt_test_type(f.test, "j");
    check(epic_part_shown(f.app, &f.app->epics->list[0]) == 3U && kt_test_contains(f.test, "plan it with its agent"), "j picks the next part");
    kt_test_type(f.test, "j");
    check(kt_test_contains(f.test, "Runs on") && kt_test_contains(f.test, "any computer that is free"), "a part says which computer it asks for");
    kt_test_type(f.test, "kkkk");
    check(kt_test_contains(f.test, "studio"), "or ran on");
    kt_test_type(f.test, "jjj");
    check(!kt_test_contains(f.test, "Runs on"), "and nothing when it is this one");
    check(set_epic(f.app, "running", "done", "planning") && epic_part_shown(f.app, &f.app->epics->list[0]) == 3U, "the picked part stays picked in a new answer");
    kt_test_type(f.test, "\r");
    check(!strcmp(selected_head(f.app)->branch, "notes-search-plan"), "Enter opens the conversation that plans it");
    kt_test_resize(f.test, 80, 24);
    show(&f, 1U);
    check(kt_test_contains(f.test, "2 of 5 done") && kt_test_contains(f.test, "being planned"), "a small terminal shows it too");
    close_app(&f);
    if (!open_app(&f, 80, 24, true) || !set_epic(f.app, "running", "done", "planning")) { check(false, "the page opens in ASCII"); return; }
    show(&f, 1U);
    check(kt_test_contains(f.test, "store") && kt_test_contains(f.test, "being planned"), "and so does an ASCII one");
    close_app(&f);
}

/* ---- actions ---------------------------------------------------------------------- */

/* A key that opens a confirmation, and the answer: both arrive together,
 * since the confirmation reads its keys itself. */
static void test_actions(void) {
    struct fixture f;
    bool ok = open_app(&f, 150, 46, false) && set_epic(f.app, "proposed", "waiting", "waiting");
    if (!ok) { check(false, "the actions have an epic"); return; }
    show(&f, 0U);
    check(kt_test_contains(f.test, "waits for your approval"), "the head that proposed an epic shows it");
    kt_test_type(f.test, "En");
    check(!ran("approve") && strstr(f.app->notice, "nothing ran"), "refusing the approval runs nothing");
    kt_test_type(f.test, "Ey");
    check(ran("epic approve notes --accept " DIGEST), "an approval names the version that was shown");
    f.app->notice[0] = '\0';
    kt_test_type(f.test, "Ly");
    check(!ran("land"), "an epic that is not finished does not land");
    (void)set_epic(f.app, "running", "failed", "planning");
    show(&f, 1U);
    kt_test_type(f.test, "Ty");
    check(ran("epic retry sync --epic notes"), "T runs the failed part again");
    kt_test_type(f.test, "c");
    check(ran("epic continue notes"), "c goes on with an epic that needs help");
    (void)set_epic(f.app, "finished", "done", "done");
    show(&f, 1U);
    kt_test_type(f.test, "Ly");
    check(ran("epic land notes"), "L lands a finished epic");
    close_app(&f);
}

/* ---- Inbox --------------------------------------------------------------------------- */

static bool listed(struct app *app, enum inbox_section section) {
    size_t i;
    inbox_build(app);
    for (i = 0; app->inbox && i < app->inbox->count; i++)
        if (app->inbox->entries[i].kind == INBOX_EPIC) return app->inbox->entries[i].section == section;
    return section == INBOX_SECTIONS;
}

static void test_inbox(void) {
    struct fixture f;
    bool ok = open_app(&f, 150, 46, false);
    char names[64];
    if (!ok) { check(false, "Inbox opens"); return; }
    check(set_epic(f.app, "proposed", "waiting", "waiting") && listed(f.app, INBOX_DECISIONS), "an epic to approve is a decision");
    check(set_epic(f.app, "running", "running", "planning") && listed(f.app, INBOX_SECTIONS), "one that runs is not listed");
    check(set_epic(f.app, "running", "failed", "conflict") && listed(f.app, INBOX_FAILED), "one with a failed part is under Failed");
    epic_troubled(&f.app->epics->list[0], names, sizeof(names));
    check(!strcmp(names, "sync and search"), "which names the parts");
    check(set_epic(f.app, "finished", "done", "done") && listed(f.app, INBOX_RESULTS), "a finished one is ready to land");
    close_app(&f);
}

/* The goal's own criteria: how many pass, and on which commit. */
static bool set_goal(struct app *app, const char *goal) {
    char text[1024];
    snprintf(text, sizeof(text), "HYDRA_EPICS\t1\nE\tnotes\trunning\t1\t1\tarchitect\tnotes-epic\tA notes app\nP\tstore\tdone\t-\t-\trun_1\tnotes-store\t-\tdone\n%sEND\n", goal);
    return accept_text(app, text);
}
static void test_goal(void) {
    struct fixture f;
    bool ok = open_app(&f, 150, 46, false) && set_epic(f.app, "running", "failed", "planning");
    if (!ok) { check(false, "the fixture opens"); return; }
    show(&f, 1U);
    check(!kt_test_contains(f.test, "goal"), "an epic without criteria says nothing about them");
    check(set_goal(f.app, "G\t2\t3\tabc\tcurrent\nC\tfinds\tpass\t-\t-\tA search finds a note\nC\tfast\tfail\tfell\texit 2\tIt answers at once\n") &&
          f.app->epics->list[0].goal_pass == 2U && f.app->epics->list[0].goal_total == 3U, "the criteria of the goal are read");
    show(&f, 1U);
    check(kt_test_contains(f.test, "goal: 2 of 3 pass") && !kt_test_contains(f.test, "earlier commit"), "the page says how many pass");
    check(set_goal(f.app, "G\t2\t3\tabc\tearlier\n"), "a measurement of an earlier commit is read");
    show(&f, 1U);
    check(kt_test_contains(f.test, "goal: 2 of 3 pass (earlier commit)"), "and the page says that it is one");
    check(set_goal(f.app, "G\t0\t3\t-\tnever\n"), "criteria that were never measured are read");
    show(&f, 1U);
    check(kt_test_contains(f.test, "goal not measured yet"), "and the page says so");
    check(!set_goal(f.app, "G\t4\t3\tabc\tcurrent\n") && !accept_text(f.app, "HYDRA_EPICS\t1\nG\t1\t1\tabc\tcurrent\nEND\n"), "a count that cannot be is refused");
    close_app(&f);
}

int main(void) {
    test_reading(); test_several(); test_page(); test_actions(); test_inbox(); test_goal();
    return failures ? 1 : 0;
}
