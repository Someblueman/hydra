#define _XOPEN_SOURCE 700
#include "fleet/terminal/terminal.h"
#include "fleet/head/helper.h"
#include "fleet/head/start.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra tail: what a head's terminal shows. */

static const struct f_caller by = {.command = "tail"};
#define USAGE "run hydra tail <branch> [-n|--lines <N>] [-f|--follow]"

struct watched { const char *branch, *session; char project[64]; int64_t lines; };

static void on_stop(int number) { f_stopped = number; }
static int show_once(const struct watched *w) {
    char target[F_TMUX_TARGET], start[32]; char *argv[] = {(char *)"tmux", (char *)"capture-pane", (char *)"-t", target, (char *)"-p", (char *)"-S", start, NULL};
    if (!f_session_target(w->session, target) || f_format(start, sizeof(start), "-%lld", (long long)w->lines)) return 1;
    printf("=== %s (%s) - last %lld lines ===\n", w->branch, w->session, (long long)w->lines);
    return helper_run(argv);
}
/* Draws the screen again when it changed, until Ctrl-C or the session ends. */
static int follow(const struct watched *w) {
    struct sigaction stop = {.sa_handler = on_stop}; char *before = NULL, *now = NULL; bool there = true;
    printf("Tailing session '%s' (Ctrl-C to exit)...\n---\n", w->session);
    (void)sigemptyset(&stop.sa_mask); (void)sigaction(SIGINT, &stop, NULL);
    while (!f_stopped && there && !ferror(stdout)) {
        now = session_text(w->session, w->lines);
        if (now && (!before || strcmp(before, now))) printf("\033[2J\033[H=== %s (%s) ===\n%s", w->branch, w->session, now);
        (void)fflush(stdout);
        there = now || f_session_there(w->session, w->project);
        if (now) { free(before); before = now; }
        if (there && !f_stopped) f_pause(1000);
    }
    free(before);
    printf("\n---\n%s\n", there ? "Stopped tailing." : "The session has ended.");
    return 0;
}
static int tail_head(struct watched *w, const struct f_head *head, bool following) {
    char *session = f_head_field(head, "session"), *mode = f_head_field(head, "terminal-mode"); int status = 1;
    w->session = session;
    if (!session || !*session) (void)f_say_no(&by, "not_found", "run hydra list", "No session found for branch '%s'", w->branch);
    else if ((mode && !strcmp(mode, "headless")) || !strcmp(session, "-")) {
        printf("=== %s (headless; no terminal pane) ===\nUse 'hydra exec --branch %s ...' to run commands and collect result artifacts.\n", w->branch, w->branch);
        status = 0;
    } else if (!f_session_there(session, w->project)) fprintf(stderr, "Error: Session '%s' is not running\n", session);
    else status = following ? follow(w) : show_once(w);
    free(session); free(mode);
    return status;
}
int tail_command(int argc, char **argv) {
    struct watched w = {.lines = 50}; bool following = false; struct f_head head;
    const struct f_option options[] = {{.name = "-n", .number = &w.lines, .most = 1000000}, {.name = "--lines", .number = &w.lines, .most = 1000000},
        {.name = "-f", .flag = &following}, {.name = "--follow", .flag = &following}, {.name = NULL}};
    if (!f_options_among(&by, options, &argc, argv)) return 1;
    if (argc != 1) { (void)f_say_no(&by, "invalid_input", USAGE, "%s", argc ? "Too many arguments" : "Branch name required"); return 1; }
    w.branch = argv[0];
    if (!f_head_of_branch(w.branch, &head)) { (void)f_say_no(&by, "not_found", "run hydra list", "No session found for branch '%s'", w.branch); return 1; }
    return f_copy(w.project, sizeof(w.project), head.project) ? 1 : tail_head(&w, &head, following);
}
