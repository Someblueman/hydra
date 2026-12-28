#define _XOPEN_SOURCE 700
#include "fleet/centre/centre.h"
#include "fleet/head/helper.h"
#include "fleet/head/start.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

/* --- which hydra-tui --- */

#define VERSION "Hydra TUI " F_VERSION " protocol 2\n"
static unsigned patience(void) {
    const char *text = getenv("HYDRA_TUI_TIMEOUT_SECONDS"); long seconds = text && *text && strspn(text, "0123456789") == strlen(text) && strlen(text) < 5 ? strtol(text, NULL, 10) : 0;
    return seconds > 0 ? (unsigned)seconds : 2U;
}
static bool of_this_release(const char *path) {
    char *argv[] = {(char *)path, (char *)"--version", NULL}; struct f_capture cap = {0}; bool same;
    if (access(path, X_OK)) return false;
    same = !f_run(argv, NULL, 0, patience(), &cap) && !cap.status && cap.out && !strcmp(cap.out, VERSION);
    f_capture_free(&cap);
    return same;
}
bool tui_find(char path[F_PATH]) {
    static const char *const places[] = {"../build/hydra-tui", "../libexec/hydra/hydra-tui"}; const char *own = getenv("HYDRA_TUI_BIN"), *bin = getenv("HYDRA_BIN_DIR");
    if (own && *own) return !f_copy(path, F_PATH, own) && of_this_release(path);
    for (size_t i = 0; bin && i < sizeof(places) / sizeof(places[0]); i++) if (!f_path(path, F_PATH, bin, places[i]) && of_this_release(path)) return true;
    return false;
}

/* --- the control centre in this terminal --- */

static void leave_to_child(int number) { (void)number; }
/* A key of the terminal is the control centre's to answer; here it only must
 * not end the wait for it. The handlers are not inherited. */
static int wait_for(char *const argv[]) {
    struct sigaction ours = {.sa_handler = leave_to_child, .sa_flags = SA_RESTART}, interrupt, quit; int status;
    (void)sigemptyset(&ours.sa_mask);
    (void)sigaction(SIGINT, &ours, &interrupt); (void)sigaction(SIGQUIT, &ours, &quit);
    status = helper_run(argv);
    (void)sigaction(SIGINT, &interrupt, NULL); (void)sigaction(SIGQUIT, &quit, NULL);
    return status;
}
/* One that was killed or crashed leaves the terminal as it had it. 3 is its
 * refusal to start (no terminal, TERM=dumb, too small), which it has explained;
 * it never took the screen then, and leaving it would move the cursor. */
static void put_back(const struct termios *before, int status) {
    if (before && status && status != 2 && status != 3) (void)tcsetattr(STDIN_FILENO, TCSADRAIN, before);
    if (!isatty(STDOUT_FILENO)) return;
    if (status > 128) fputs("\033[?1049l", stdout);
    fputs("\033[?1000l\033[?1006l\033[?1002l\033[?2004l\033[0m\033[?25h", stdout);
    (void)fflush(stdout);
}
static bool expected(int status) {
    static const int ends[] = {0, 2, 3, 128 + SIGHUP, 128 + SIGINT, 128 + SIGQUIT, 128 + SIGTERM};
    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) if (status == ends[i]) return true;
    return false;
}
/* The words that start it, to free, or NULL after saying why it cannot. */
static char **command(char path[F_PATH], int argc, char **argv) {
    char **words = tui_find(path) ? calloc((size_t)argc + 4, sizeof(*words)) : NULL;
    if (!words) {
        fputs("Error: native TUI is unavailable: the control centre needs the hydra-tui helper built for Hydra " F_VERSION "\n"
            "Next: install the latest release (see Installation in the README), run 'make build-tui' in a source checkout, or rerun install.sh with HYDRA_BUILD_TUI=1 or HYDRA_TUI_ARTIFACT=/path/to/hydra-tui\n"
            "Meanwhile: 'hydra list' and 'hydra switch' work without it\n", stderr);
        return NULL;
    }
    words[0] = path; words[1] = (char *)"--hydra"; words[2] = (char *)f_hydra;
    for (int i = 0; i < argc; i++) words[i + 3] = argv[i];
    return words;
}
int tui_become(int argc, char **argv) {
    char path[F_PATH], **words = command(path, argc, argv);
    if (!words) return 1;
    execv(path, words);
    free(words);
    return 126;
}
int tui_run(int argc, char **argv) {
    char path[F_PATH], **words = command(path, argc, argv); struct termios before; bool known; int status;
    if (!words) return 1;
    known = !tcgetattr(STDIN_FILENO, &before);
    status = wait_for(words);
    free(words);
    put_back(known ? &before : NULL, status);
    if (!expected(status)) fprintf(stderr, "Error: native TUI exited unexpectedly with status %d\n", status);
    return status;
}

/* --- one instance in a terminal of its own --- */

static char *tmux_says(const char *socket, const char *const words[]) {
    const char *args[10] = {"-S", socket}; size_t at = *socket ? 2 : 0;
    for (size_t i = 0; words[i] && at < 9; i++) args[at++] = words[i];
    return terminal_ask(args);
}
/* A session is known by its ID once its environment says whose it is: a name
 * could mean another one, and nothing may be typed into that. */
static bool belongs(const char *socket, const char *id, const char *name, const char *value) {
    char wanted[160], *found = tmux_says(socket, (const char *const[]){"show-environment", "-t", id, name, NULL}); bool same;
    same = found && !f_format(wanted, sizeof(wanted), "%s=%s", name, value) && !strcmp(found, wanted);
    free(found);
    if (!same) fprintf(stderr, "Attachment refused: tmux %s does not match the selected instance\n", name);
    return same;
}
static bool current(const struct f_head *head, const char *instance) { return f_record_is(head->directory, "current-instance", instance); }
/* The ID of the instance's session, to free. */
static char *session_of_instance(const struct f_head *head, const char *instance, const char *socket) {
    char record[F_PATH], target[F_TMUX_TARGET], *session = NULL, *id = NULL;
    if (f_format(record, sizeof(record), "%s/instances/%s", head->directory, instance) || !current(head, instance) || !f_record_is(record, "instance-id", instance)) {
        fputs("Attachment refused: the selected instance is no longer current\n", stderr);
        return NULL;
    }
    if ((session = f_record_text(record, "session")) && *session && !f_format(target, sizeof(target), "=%s:", session)) id = tmux_says(socket, (const char *const[]){"display-message", "-p", "-t", target, "#{session_id}", NULL});
    free(session);
    if (id && *id && belongs(socket, id, "HYDRA_PROJECT_ID", head->project) && belongs(socket, id, "HYDRA_HEAD_ID", head->id) && belongs(socket, id, "HYDRA_INSTANCE_ID", instance) && current(head, instance)) return id;
    free(id);
    return NULL;
}
int tui_attach(int argc, char **argv) {
    const char *inside = getenv("TMUX"); struct f_head head; char *asked = NULL, *id; const char *socket = argc == 3 ? argv[2] : "";
    if ((argc != 2 && argc != 3) || !f_valid_id(argv[0], "head_") || !f_valid_id(argv[1], "instance_")) return 2;
    if (!*socket && inside && *inside) {
        if (!(asked = terminal_ask((const char *const[]){"display-message", "-p", "#{socket_path}", NULL}))) return 1;
        socket = asked;
    }
    if (*socket && *socket != '/') { free(asked); return 2; }
    if (!f_project_id(head.project) || f_copy(head.id, sizeof(head.id), argv[0]) || f_format(head.directory, sizeof(head.directory), "%s/projects/%s/heads/%s", f_state_root(), head.project, head.id) ||
        !(id = session_of_instance(&head, argv[1], socket))) { free(asked); return 1; }
    (void)unsetenv("TMUX");
    if (*socket) (void)execlp("tmux", "tmux", "-S", socket, "attach-session", "-t", id, (char *)NULL);
    else (void)execlp("tmux", "tmux", "attach-session", "-t", id, (char *)NULL);
    free(id); free(asked);
    return 127;
}
