/* The control centre's input boundary, driven through the real loop with the
 * runtime's headless driver: bytes go in as a terminal would send them, the
 * runtime decodes them, and the application's own update routes the events.
 * No terminal, no real time: the Escape and sequence waits are advanced. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "../../src/tui/internal.h"
#include "../../src/tui/../kettle/workspace.h"
#include "../../src/tui/actions.h"
#include "../../src/tui/loop.h"
#include "../../src/tui/observations.h"
#include "../../src/tui/plan_view.h"
#include "../../src/tui/run_text.h"
#include "../../src/tui/statistics_view.h"
#include "../../src/tui/terminals.h"
#include "../../src/tui/transcript.h"
#include "../../src/tui/work.h"
#include "../../src/tui/attention.h"
#include "../../src/tui/inbox.h"
#include "../../src/kettle/testing.h"
#include <sys/stat.h>
#include <time.h>

struct fixture { struct app *app; struct kt_test *test; };

static bool fixture_open(struct fixture *f) {
    struct kt_options options;
    f->test = NULL;
    f->app = calloc(1U, sizeof(*f->app));
    if (!f->app) return false;
    /* Observations fail at once instead of running a real hydra, and the
     * head snapshot cannot start (tui_no_snapshot.c): the model is the one a
     * case builds. */
    f->app->hydra = "/nonexistent/hydra";
    f->app->cols = 80; f->app->rows = 24;
    f->app->no_color = true;
    f->app->view = 7;
    tui_options(f->app, &options);
    f->test = kt_test_new(&tui_app, f->app, 80, 24, &options);
    if (f->test) f->app->program = kt_test_program(f->test);
    return f->test != NULL;
}

/* Work with its conversation focused: Esc brings focus back to the list. */
static void focus_conversation(struct app *app) {
    if (native_workspace_init(app)) app->workspace->layout.focus = WORK_PANE_CONVERSATION;
}

static bool conversation_focused(const struct app *app) {
    return app->workspace && app->workspace->layout.focus == WORK_PANE_CONVERSATION;
}

static void fixture_close(struct fixture *f) {
    struct app *app = f->app;
    kt_test_free(f->test);
    if (!app) return;
    app->program = NULL; app->cmds = NULL;
    free(app->workflows);
    native_workspace_destroy(app);
    native_terminals_destroy(app);
    native_observations_destroy(app);
    native_attention_destroy(app);
    statistics_destroy(app);
    transcript_free(app->transcript);
    frame_free(app);
    free(app);
}

/* One head, so keys that act on heads have something to act on. */
static void one_head(struct app *app) {
    app->model.head_count = 1;
    copy_text(app->model.heads[0].branch, TEXT, "feature-one");
    copy_text(app->model.heads[0].head_id, sizeof(app->model.heads[0].head_id), "head_one");
}

static void type(struct fixture *f, const char *bytes) { kt_test_type(f->test, bytes); }

/* Hydra's chords need no agent view: with nothing attached the leader is
 * held and shown, a key that completes nothing is named and dropped, and the
 * case of a letter decides the command. */
static bool chords_without_agent(struct fixture *f) {
    struct app *app;
    char text[512];
    bool ok;
    app = f->app;
    ok = !key_pending_text(app, text, sizeof(text));
    if (ok) type(f, "\x1c");
    ok = ok && key_pending_text(app, text, sizeof(text)) && kt_test_running(f->test);
    ok = ok && !strncmp(text, "Ctrl-\\ ", 7) && strstr(text, "Tab leave input") && strstr(text, "q quit");
    ok = ok && kt_test_contains(f->test, "Ctrl-\\ ");
    if (ok) type(f, "Q");
    ok = ok && !key_pending_text(app, text, sizeof(text)) && kt_test_running(f->test);
    ok = ok && !strcmp(app->notice, "Ctrl-\\ Q is not bound; nothing was sent to the agent");
    if (ok) type(f, "\x1c\x1c");
    ok = ok && !key_pending_text(app, text, sizeof(text)) && kt_test_running(f->test) && !app->terminals;
    if (ok) type(f, "\x1cq");
    ok = ok && !kt_test_running(f->test) && kt_test_status(f->test) == 0;
    return ok;
}

/* Hint text follows the bindings: a rebound action shows its new chord, and
 * an unbound one falls back or is left out. */
static bool hints_follow_keys(struct fixture *unused) {
    static const char keys[] = "terminal.leave = f2\nterminal.reconnect = none\n";
    struct app *app = calloc(1U, sizeof(*app));
    char text[256], error[128];
    bool ok;
    (void)unused;
    if (!app) return false;
    ok = kt_keymap_configure(&native_keys(app)->map, keys, sizeof(keys) - 1U, error, sizeof(error));
    key_hint(app, text, sizeof(text), " / ",
             "A|a or {terminal.reconnect} reconnect~a reconnect|{terminal.close} close|{terminal.reconnect} again|{no.such} key|B");
    ok = ok && !strcmp(text, "A / a reconnect / Ctrl-\\ x close / B");
    key_hint(app, text, 6, " / ", "{terminal.close} closes");
    ok = ok && strlen(text) == 5;
    ok = ok && key_text(app, KEY_TERMINAL_LEAVE, text, sizeof(text)) && !strcmp(text, "F2");
    ok = ok && !key_text(app, KEY_TERMINAL_RECONNECT, text, sizeof(text)) && !text[0];
    free(app);
    return ok;
}

/* A paste, however long and whatever it holds, runs no command; the key
 * after it does. A mouse report too long to be one is drained the same way. */
static bool oversized_input(struct fixture *f, bool paste) {
    static char data[8300];
    const char *prefix = paste ? "\033[200~" : "\033[<0;";
    const char *suffix = paste ? "q:kill\r\033[201~" : ";5q";
    size_t prefix_size = strlen(prefix), suffix_size = strlen(suffix), offset;
    bool ok;
    one_head(f->app);
    memset(data, '9', sizeof(data));
    memcpy(data, prefix, prefix_size);
    memcpy(data + sizeof(data) - suffix_size, suffix, suffix_size);
    /* In pieces, as a terminal delivers it, with pauses longer than any key wait. */
    for (offset = 0; offset < sizeof(data); offset += 100U) {
        size_t piece = sizeof(data) - offset < 100U ? sizeof(data) - offset : 100U;
        kt_test_input(f->test, data + offset, piece);
        if (paste) kt_test_advance(f->test, 500);
    }
    ok = kt_test_running(f->test) && f->app->view == 7 && !f->app->marked_count && !f->app->modal_count;
    if (paste) ok = ok && !strcmp(f->app->notice, "bracketed paste ignored");
    type(f, "q");
    ok = ok && !kt_test_running(f->test);
    return ok;
}
static bool oversized_paste(struct fixture *f) { return oversized_input(f, true); }
static bool oversized_csi(struct fixture *f) { return oversized_input(f, false); }

/* An arrow key that stalls after "ESC [" is not Escape and is not the keys
 * of its tail: A would mark every head. The key after the tail works. */
static bool stalled_sequence(struct fixture *f) {
    bool ok;
    one_head(f->app);
    focus_conversation(f->app);
    type(f, "\033[");
    kt_test_advance(f->test, 149);
    type(f, "B");
    ok = conversation_focused(f->app) && !f->app->marked_count;
    type(f, "\033[");
    kt_test_advance(f->test, 150);
    ok = ok && conversation_focused(f->app);
    type(f, "1;5A");
    ok = ok && !f->app->marked_count && conversation_focused(f->app);
    work_focus_list(f->app);
    type(f, "A");
    ok = ok && f->app->marked_count == 1;
    return ok;
}

/* Escape acts after its short wait; Escape and a key in quick succession are
 * both handled, in that order. */
static bool escape_then_key(struct fixture *f) {
    bool ok;
    one_head(f->app);
    focus_conversation(f->app);
    type(f, "\033");
    kt_test_advance(f->test, 19);
    ok = conversation_focused(f->app);
    kt_test_advance(f->test, 1);
    ok = ok && !conversation_focused(f->app);
    focus_conversation(f->app);
    type(f, "\033q");
    ok = ok && !conversation_focused(f->app) && !kt_test_running(f->test);
    return ok;
}

/* Over the result overlay the arrow and page keys scroll it; none of their
 * bytes closes it or runs a command. Any of them closes help, nothing more. */
static bool keys_over_overlays(struct fixture *f) {
    char text[2048] = "";
    int i;
    bool ok;
    one_head(f->app);
    for (i = 0; i < 100; i++) text_append(text, sizeof(text), "line %d\n", i);
    show_result(f->app, "OUTPUT", text);
    type(f, "\033[B\033[B\033[A\033[6~");
    ok = f->app->result_open && f->app->result_scroll == 13 && !f->app->marked_count && f->app->view == 7;
    type(f, "\033");
    kt_test_advance(f->test, 20);
    ok = ok && !f->app->result_open;
    type(f, "?");
    ok = ok && f->app->help;
    /* Help scrolls with the arrows and closes with Esc; nothing else acts. */
    type(f, "\033[B\033[B\033[A");
    ok = ok && f->app->help && f->app->help_scroll == 1;
    type(f, "\033");
    kt_test_advance(f->test, 20);
    ok = ok && !f->app->help && !f->app->marked_count && f->app->view == 7;
    return ok;
}

/* q closes the output viewer as Esc does and never quits Hydra from inside
 * it; the viewer's footer does not offer quitting. */
static bool q_closes_output(struct fixture *f) {
    bool ok;
    one_head(f->app);
    show_result(f->app, "REMOVAL OUTPUT", "untracked files\n");
    /* An arrow scrolls nothing here; it only draws the viewer. */
    type(f, "\033[A");
    ok = f->app->result_open && kt_test_contains(f->test, "REMOVAL OUTPUT") && !kt_test_contains(f->test, "q quit");
    type(f, "q");
    kt_test_advance(f->test, 1);
    ok = ok && !f->app->result_open && kt_test_running(f->test) && f->app->view == 7;
    return ok;
}

/* A prompt waits inside the key handler while the loop runs: what follows in
 * the input is its text, a paste is text and cannot submit (its line break
 * is a blank), Enter submits. With nothing left to read it gives up rather
 * than wait. */
static bool prompt_takes_input(struct fixture *f) {
    bool ok;
    one_head(f->app);
    type(f, "/fea\033[200~tu\rre\033[201~-x\177\177\r");
    ok = !strcmp(f->app->search, "featu re") && !f->app->modal_count && kt_test_running(f->test);
    type(f, "/zzz");
    ok = ok && !strcmp(f->app->search, "featu re") && !f->app->modal_count && kt_test_running(f->test);
    ok = ok && !kt_test_contains(f->test, "Search heads");
    return ok;
}

/* A hydra that answers a proposal request with files that do not exist: the
 * plan cannot be read, and nothing else says so. */
static bool unreadable_proposal(char *path, size_t size) {
    static const char script[] = "#!/bin/sh\nprintf 'HYDRA_PLAN_PROPOSAL\\t1\\nP\\t/nonexistent/draft.json\\t/nonexistent/policy.json\\n'\n";
    const char *dir = getenv("TMPDIR");
    int fd;
    snprintf(path, size, "%s/hydra-input-plan.XXXXXX", dir && dir[0] ? dir : "/tmp");
    fd = mkstemp(path);
    if (fd < 0) return false;
    if (write(fd, script, sizeof(script) - 1U) != (ssize_t)(sizeof(script) - 1U) || fchmod(fd, 0700) || close(fd)) {
        (void)unlink(path);
        return false;
    }
    return true;
}

/* The Plan page of a head whose published plan cannot be read. */
static bool publish_unreadable_plan(struct fixture *f, char *script, size_t size) {
    one_head(f->app);
    if (!f->app->inbox) f->app->inbox = calloc(1U, sizeof(*f->app->inbox));
    if (!f->app->inbox || !unreadable_proposal(script, size)) return false;
    f->app->hydra = script;
    f->app->inbox->plan_count = 1U;
    copy_text(f->app->inbox->plans[0].branch, TEXT, "feature-one");
    work_focus_page(f->app, WORK_PLAN);
    return true;
}

/* A plan key is never dropped without a word: a published plan that cannot be
 * opened (its head is not listed, or its files cannot be read) says so, and
 * nothing is approved or sent back. */
static bool plan_keys_say_why(struct fixture *f) {
    char script[512] = "";
    bool ok;
    if (!publish_unreadable_plan(f, script, sizeof(script))) return false;
    type(f, "E");
    ok = f->app->notice[0] && !f->app->result_open && !f->app->modal_count && !strstr(f->app->notice, "malformed");
    f->app->notice[0] = '\0';
    type(f, "F");
    ok = ok && f->app->notice[0] && !f->app->result_open && !f->app->modal_count;
    f->app->notice[0] = '\0';
    plan_action_approve_published(f->app, "no-such-head");
    ok = ok && f->app->notice[0] && strstr(f->app->notice, "no-such-head");
    f->app->notice[0] = '\0';
    plan_action_return_published(f->app, "no-such-head");
    ok = ok && f->app->notice[0] && strstr(f->app->notice, "no-such-head");
    native_plan_destroy(f->app);
    (void)unlink(script);
    return ok;
}

/* The head a run recorded for its result is the one to review and land, even
 * where the first of several workers comes before it. */
static bool recorded_result_leads(struct fixture *f) {
    static const char *const heads[][2] = {{"part-a", "worker"}, {"part-b", "worker"}, {"feature-one", "result"}};
    struct app *app = f->app;
    char branch[TEXT] = "";
    size_t i;
    app->workflows = calloc(1U, sizeof(*app->workflows));
    if (!app->workflows) return false;
    app->workflows->run_count = 1U;
    for (i = 0; i < sizeof(heads) / sizeof(heads[0]); i++) {
        struct workflow_head *h = &app->workflows->heads[app->workflows->head_count++];
        copy_text(h->branch, sizeof(h->branch), heads[i][0]);
        copy_text(h->role, sizeof(h->role), heads[i][1]);
    }
    if (!run_result_branch(app, 0, branch, sizeof(branch)) || strcmp(branch, "feature-one")) return false;
    app->workflows->head_count = 2U;
    return !run_result_branch(app, 0, branch, sizeof(branch));
}

/* Enter on a step of the Run page focuses its head's conversation: beside the
 * page on a wide screen, in the shared pane on a narrow one, and in place of
 * two other agents shown side by side. */
static bool step_opens_conversation(struct fixture *f) {
    static const int widths[] = {140, 80, 140};
    struct app *app = f->app;
    bool ok = true;
    size_t i;
    one_head(app);
    app->workflows = calloc(1U, sizeof(*app->workflows));
    if (!app->workflows || !native_workspace_init(app)) return false;
    app->workflows->run_count = app->workflows->node_count = 1U;
    copy_text(app->workflows->nodes[0].id, sizeof(app->workflows->nodes[0].id), "build");
    copy_text(app->workflows->nodes[0].head, sizeof(app->workflows->nodes[0].head), "feature-one");
    for (i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        app->cols = widths[i]; app->rows = 40;
        work_frame_mode(app);
        app->run_row = true;
        work_focus_page(app, WORK_RUN);
        ok = ok && work_focused_page(app) == WORK_RUN;
        if (i == 2U) app->workspace->agents.first = kt_workspace_split(&app->workspace->layout, WORK_PANE_CONVERSATION, KT_COLUMNS, 500);
        run_step_open(app);
        ok = ok && !app->run_row && conversation_focused(app) && !app->workspace->agents.first &&
            work_focused_page(app) == WORK_CONVERSATION;
    }
    return ok;
}

/* Frames drawn in a second without input. */
static size_t frames_in_a_second(struct fixture *f) {
    size_t before = kt_test_frames(f->test);
    kt_test_advance(f->test, 1000);
    return kt_test_frames(f->test) - before;
}

/* A working step moves; the frame rests again when the step ends, and with
 * --no-motion it never moves. */
static bool motion_follows_work(struct fixture *f) {
    struct kt_options options;
    struct app *app = f->app;
    bool ok;
    kt_test_free(f->test);
    app->no_color = false; app->theme = 1; app->cols = 140; app->rows = 40;
    tui_options(app, &options);
    options.profile = KT_PROFILE_TRUECOLOR;
    app->program = NULL;
    f->test = kt_test_new(&tui_app, app, 140, 40, &options);
    if (!f->test) return false;
    app->program = kt_test_program(f->test);
    one_head(app);
    app->workflows = calloc(1U, sizeof(*app->workflows));
    if (!app->workflows) return false;
    app->workflows->run_count = app->workflows->node_count = 1U;
    app->run_row = true;
    copy_text(app->workflows->nodes[0].id, sizeof(app->workflows->nodes[0].id), "build");
    copy_text(app->workflows->nodes[0].state, sizeof(app->workflows->nodes[0].state), "running");
    app->workflows->nodes[0].started = -1;
    type(f, "\t");
    ok = app->motion.timer && frames_in_a_second(f) >= 6U;
    app->still = true;
    (void)frames_in_a_second(f);
    ok = ok && !app->motion.timer && frames_in_a_second(f) <= 1U;
    app->still = false;
    type(f, "\t");
    ok = ok && app->motion.timer;
    copy_text(app->workflows->nodes[0].state, sizeof(app->workflows->nodes[0].state), "succeeded");
    (void)frames_in_a_second(f);
    return ok && !app->motion.timer && frames_in_a_second(f) <= 1U;
}

/* The Plan page offers E and F in words. With the list focused they are not
 * bound, and the footer does not offer them, but the key is not dropped
 * without a word: the notice says the key works in the Plan pane. A key the
 * Plan pane does not offer for this selection (V, with no plan loaded) and
 * an ordinary unbound key stay silent. */
static bool plan_key_on_list_says_where(struct fixture *f) {
    char script[512] = "";
    bool ok;
    if (!publish_unreadable_plan(f, script, sizeof(script))) return false;
    work_focus_list(f->app);
    f->app->notice[0] = '\0';
    type(f, "E");
    ok = strstr(f->app->notice, "E (approve) works in the Plan pane") && !f->app->result_open && !f->app->modal_count;
    f->app->notice[0] = '\0';
    type(f, "F");
    ok = ok && strstr(f->app->notice, "F (request changes) works in the Plan pane");
    f->app->notice[0] = '\0';
    type(f, "V");
    ok = ok && !f->app->notice[0];
    type(f, "w");
    ok = ok && !f->app->notice[0];
    native_plan_destroy(f->app);
    (void)unlink(script);
    return ok;
}

/* Keys that arrive together cost one frame, and the frame after a resize
 * erases nothing. */
static bool frames_are_few(struct fixture *f) {
    size_t before;
    int i;
    bool ok;
    one_head(f->app);
    before = kt_test_frames(f->test);
    /* 119 presses of the help key leave help open. */
    for (i = 0; i < 119; i++) kt_test_feed(f->test, "?", 1U);
    kt_test_step(f->test);
    ok = f->app->help && kt_test_frames(f->test) > before && kt_test_frames(f->test) <= before + 2U;
    kt_test_resize(f->test, 100, 30);
    ok = ok && f->app->cols == 100 && f->app->rows == 30 && !strstr(kt_test_output(f->test, NULL), "\033[2J");
    ok = ok && kt_test_contains(f->test, "KEYBOARD HELP");
    return ok;
}

/* A question's default button is Cancel: x then Enter removes nothing, and
 * the dialog is gone. Esc closes a form without submitting it and leaves
 * the view as it was. */
static bool dialogs_default_to_cancel(struct fixture *f) {
    bool ok;
    one_head(f->app);
    type(f, "x\r");
    ok = !strcmp(f->app->notice, "Removal cancelled; nothing changed") && !f->app->modal_count && !f->app->dialogs.count;
    type(f, "/abc\033");
    kt_test_advance(f->test, 20);
    ok = ok && !f->app->search[0] && f->app->view == 7 && !f->app->dialogs.count && kt_test_running(f->test);
    return ok;
}

/* Names are cut and wrapped by the columns they take, never inside a
 * character. */
static bool text_fits_columns(struct fixture *f) {
    static const char wide[] = "\xe7\x95\x8c\xe7\x95\x8c\xe7\x95\x8c\xe7\x95\x8c";
    char out[64];
    bool ok;
    fit_text(f->app, wide, 6, out, sizeof(out));
    ok = kt_text_width(out) <= 6 && strstr(out, "\xe2\x80\xa6");
    fit_path(f->app, "/srv/\xe7\x95\x8c\xe7\x95\x8c\xe7\x95\x8c\xe7\x95\x8c/project", 14, out, sizeof(out));
    ok = ok && kt_text_width(out) <= 14 && strstr(out, "project");
    ok = ok && wrap_chunk(wide, strlen(wide), 5) == 6 && wrap_length("\xc3\xa9\xc3\xa9\xc3\xa9", 2) == 4;
    return ok && wrap_chunk("one two three", 13, 9) == 7 && wrap_length(wide, 1) == 3;
}

/* ctrl+r also asks for the remote hosts, whatever the retry delay says. */
static bool refresh_reads_remote(struct fixture *f) {
    f->app->remote_next = time(NULL) + 1000;
    type(f, "\x12");
    return f->app->remote_next < time(NULL) + 500 && !strcmp(f->app->notice, "Reading everything again");
}

static size_t lines_with(const char *path, const char *text) {
    char line[256];
    size_t n = 0;
    FILE *in = fopen(path, "r");
    while (in && fgets(line, sizeof(line), in)) n += strstr(line, text) != NULL;
    if (in) fclose(in);
    return n;
}

/* Every mark reaches the store when the client ends, also the ones behind a
 * listing and the ones queued while another command runs. */
static bool marks_survive_quit(struct fixture *f) {
    enum { MARKS = 33 };
    char directory[] = "/tmp/hydra-marks-XXXXXX", script[64], log[64];
    struct app *app = f->app;
    struct native_attention *view = calloc(1U, sizeof(*view));
    FILE *out;
    size_t i, marks;
    if (!view || !mkdtemp(directory)) { free(view); return false; }
    snprintf(script, sizeof(script), "%s/hydra", directory); snprintf(log, sizeof(log), "%s/log", directory);
    out = fopen(script, "w");
    if (!out) { free(view); return false; }
    fprintf(out, "#!/bin/sh\necho \"$3 $4\" >> '%s'\nprintf 'HYDRA_ATTENTION_SEEN\\t1\\nEND\\t0\\n'\n", log);
    fclose(out);
    (void)chmod(script, 0700);
    native_attention_destroy(app);
    app->attention = view; app->hydra = script;
    view->count = MARKS;
    for (i = 0; i < MARKS; i++) {
        view->items[i].unseen = true;
        copy_text(view->items[i].kind, sizeof(view->items[i].kind), "result");
        snprintf(view->items[i].identity, sizeof(view->items[i].identity), "%064zu", i);
        snprintf(view->items[i].revision, sizeof(view->items[i].revision), "%064zu", i);
    }
    /* The first mark's command runs while the others wait for it. */
    attention_toggle_seen(app, 0);
    native_attention_tick(app, false);
    for (i = 1; i < MARKS; i++) attention_toggle_seen(app, i);
    native_attention_destroy(app);
    marks = lines_with(log, "mark ");
    app->hydra = "/nonexistent/hydra";
    (void)remove(log); (void)remove(script); (void)remove(directory);
    if (marks != MARKS) printf("  %zu of %d marks\n", marks, (int)MARKS);
    return marks == MARKS;
}

/* Every key that does something has words in the command list; a key without
 * them is one that only moves, scrolls or types. */
static bool commands_have_words(struct fixture *f) {
    static const char *const moving[] = {"up", "down", "previous", "next", "left", "right", "pane", "top", "end", "back", "collapse",
        "expand", "workspace.open", "actions", "cancel", "keep", "clear", "line", "submit"};
    const struct kt_binding *rows = native_keys(f->app)->bindings;
    size_t i, k;
    bool ok = command_listed(KEY_HEAD_REMOVE) && command_listed(KEY_DIFF_SEND) && !command_listed(KEY_HEADS_UP);
    for (i = KEY_REVIEW_UP; i < KEY_ACTIONS; i++) {
        bool moves = false;
        for (k = 0; rows[i].name && k < sizeof(moving) / sizeof(moving[0]); k++) moves = moves || strstr(rows[i].name, moving[k]);
        if (!rows[i].name || moves || command_listed((enum key_action)i)) continue;
        printf("no words for %s\n", rows[i].name);
        ok = false;
    }
    return ok;
}

/* An agent's question: the whole command wraps in its box, what does not fit
 * is said, and a click on an answer performs it. */
static bool question_shows_whole(struct fixture *f) {
    struct app *app = f->app;
    struct head *h = &app->model.heads[0];
    size_t i;
    bool ok;
    kt_test_free(f->test);
    app->cols = 110; app->rows = 24; app->program = NULL;
    { struct kt_options options; tui_options(app, &options); f->test = kt_test_new(&tui_app, app, 110, 24, &options); }
    if (!f->test) return false;
    app->program = kt_test_program(f->test);
    one_head(app);
    copy_text(h->profile, sizeof(h->profile), "claude");
    copy_text(h->liveness, sizeof(h->liveness), "live");
    copy_text(h->waiting, sizeof(h->waiting), "permission");
    copy_text(h->waiting_since, sizeof(h->waiting_since), "1788786001");
    copy_text(h->waiting_detail, sizeof(h->waiting_detail), "Bash: make install --prefix /opt/a/rather/long/place --with-everything && rm -r build");
    type(f, "2");

    ok = kt_test_contains(f->test, "claude wants to run a command") && kt_test_contains(f->test, "$ make install") &&
        kt_test_contains(f->test, "rm -r build") && !kt_test_contains(f->test, "enter shows all of it");
    for (i = 0; i < app->hit_count; i++) if (app->hit_items[i] == CHOICE_ROW(KEY_INBOX_GOTO)) break;
    if (!ok || i == app->hit_count) return false;
    {
        char click[64];
        snprintf(click, sizeof(click), "\033[<0;%d;%dM\033[<0;%d;%dm", app->hit_left[i] + 3, app->hit_rows[i], app->hit_left[i] + 3, app->hit_rows[i]);
        type(f, click);
    }
    return app->view == 7;
}

int main(void) {
    static const struct { bool (*run)(struct fixture *); const char *name; } cases[] = {
        {chords_without_agent, "chords are held, named when unbound and case-sensitive with no agent attached"},
        {hints_follow_keys, "hints name the chords in effect and drop unbound actions"},
        {stalled_sequence, "a stalled escape sequence is neither Escape nor the keys of its tail"},
        {escape_then_key, "Escape acts after 20 ms; Escape then a key handles both"},
        {keys_over_overlays, "arrow and page keys scroll the result overlay and the help, which Esc closes"},
        {q_closes_output, "q closes the output viewer and does not quit"},
        {prompt_takes_input, "a prompt reads its text through the loop; paste cannot submit"},
        {dialogs_default_to_cancel, "a question defaults to Cancel and Esc closes a form without submitting"},
        {plan_keys_say_why, "a plan key that cannot open its published plan says why instead of doing nothing"},
        {plan_key_on_list_says_where, "a plan key pressed with the list focused says which pane takes it"},
        {recorded_result_leads, "the head a run recorded for its result is the one to land"},
        {step_opens_conversation, "Enter on a run's step focuses its head's conversation at every width"},
        {commands_have_words, "every key that acts is named in the command list"},
        {question_shows_whole, "a long command shows whole and a click on an answer performs it"},
        {motion_follows_work, "a working step moves, and the screen rests when it ends or motion is off"},
        {text_fits_columns, "names are cut and wrapped by columns, never inside a character"},
        {refresh_reads_remote, "ctrl+r reads the remote hosts again too"},
        {marks_survive_quit, "marks queued behind a running command all reach the seen store"},
        {frames_are_few, "a burst of keys is one frame; a resize erases nothing"},
        {oversized_paste, "oversized paste stays inert until its terminator, across stalls"},
        {oversized_csi, "oversized CSI stays inert until its terminator"}
    };
    size_t i;
    bool passed = true;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct fixture f;
        bool ok = fixture_open(&f) && cases[i].run(&f);
        fixture_close(&f);
        printf("[%s] %s\n", ok ? "PASS" : "FAIL", cases[i].name);
        passed = passed && ok;
    }
    return passed ? 0 : 1;
}
