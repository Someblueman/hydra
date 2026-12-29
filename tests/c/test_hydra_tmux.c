#define _POSIX_C_SOURCE 200809L
#include "hydra_tmux.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned failures;
static void check(bool condition, const char *what) {
    if (condition) return;
    fprintf(stderr, "FAIL: %s\n", what);
    failures++;
}
/* The words of a call, each in brackets. By value: a call may be copied. */
static void says(struct tmux_call call, const char *wanted) {
    char line[2048] = ""; size_t used = 0; char **argv = tmux_argv(&call);
    for (size_t i = 0; argv[i]; i++) used += (size_t)snprintf(line + used, sizeof(line) - used, "[%s]", argv[i]);
    if (!strcmp(line, wanted)) return;
    fprintf(stderr, "FAIL: wanted %s\n         got %s\n", wanted, line);
    failures++;
}
static void same(char *text, const char *wanted, const char *what) {
    check(text && !strcmp(text, wanted), what);
    free(text);
}

static void call_cases(void) {
    struct tmux_call call = tmux_attach("$3"); char *settings[] = {(char *)"A=1", (char *)"B=2"};
    says(call, "[tmux][attach-session][-t][$3]");
    call.socket = ""; says(call, "[tmux][attach-session][-t][$3]");
    call.socket = "/tmp/s"; says(call, "[tmux][-S][/tmp/s][attach-session][-t][$3]");
    says(tmux_screen("=a:", (struct tmux_view){.lines = 50}), "[tmux][capture-pane][-p][-t][=a:][-S][-50]");
    says(tmux_screen("=a:", (struct tmux_view){.lines = 0}), "[tmux][capture-pane][-p][-t][=a:][-S][0]");
    says(tmux_screen("=a:", (struct tmux_view){.lines = TMUX_VISIBLE, .colours = true, .joined = true, .utf8 = true}), "[tmux][-u][capture-pane][-p][-t][=a:][-e][-J]");
    says(tmux_new_session("a", "/w", settings, 2, "run"), "[tmux][new-session][-d][-s][a][-c][/w][-e][A=1][-e][B=2][run]");
    says(tmux_new_session("a", "/w", settings, 0, NULL), "[tmux][new-session][-d][-s][a][-c][/w]");
    says(tmux_panes(TMUX_OF_WINDOW, NULL, NULL), "[tmux][list-panes]");
    says(tmux_panes(TMUX_OF_SESSION, "=a:", "f"), "[tmux][list-panes][-s][-t][=a:][-F][f]");
    says(tmux_panes(TMUX_OF_SERVER, NULL, "f"), "[tmux][list-panes][-a][-F][f]");
    says(tmux_ask(NULL, "f"), "[tmux][display-message][-p][f]");
    says(tmux_ask("=a:", "f"), "[tmux][display-message][-p][-t][=a:][f]");
    says(tmux_type("=a:0.0", "-l"), "[tmux][send-keys][-t][=a:0.0][-l][--][-l]");
}
static void environment_cases(void) {
    char socket[16];
    (void)unsetenv("TMUX"); (void)unsetenv("TMUX_PANE");
    check(!tmux_inside() && !*tmux_own_pane(), "no terminal of tmux");
    check(tmux_own_socket(socket, sizeof(socket)) && !*socket, "outside tmux there is no socket, which is no failure");
    says(tmux_show("=a:"), "[tmux][attach-session][-t][=a:]");
    (void)setenv("TMUX", "", 1);
    check(!tmux_inside(), "an empty TMUX is outside");
    (void)setenv("TMUX", "/tmp/a,b,12,3", 1); (void)setenv("TMUX_PANE", "%4", 1);
    check(tmux_inside() && !strcmp(tmux_own_pane(), "%4"), "inside tmux");
    check(tmux_own_socket(socket, sizeof(socket)) && !strcmp(socket, "/tmp/a,b"), "a comma in the path of the socket stays");
    says(tmux_show("=a:"), "[tmux][switch-client][-t][=a:]");
    (void)setenv("TMUX", "/tmp/a", 1);
    check(!tmux_own_socket(socket, sizeof(socket)), "a TMUX without its other parts");
    (void)setenv("TMUX", "a,1,2", 1);
    check(!tmux_own_socket(socket, sizeof(socket)), "a socket that is no absolute path");
    (void)setenv("TMUX", "/tmp/longer-than-this,1,2", 1);
    check(!tmux_own_socket(socket, sizeof(socket)), "a socket is never cut");
}
static void text_cases(void) {
    struct tmux_guard guard = tmux_guard("$1", "p", "h", "i"); struct hydra_text line = {0};
    check(tmux_recent("tmux 3.0") && tmux_recent("tmux 3.5a") && tmux_recent("tmux next-3.6") && tmux_recent("tmux 10.1"), "versions that are new enough");
    check(!tmux_recent("tmux 2.9a") && !tmux_recent("tmux") && !tmux_recent("") && !tmux_recent(NULL), "versions that are not");
    same(tmux_literal("date +%s #1"), "date +%%s ##1", "tmux expands nothing in a literal command");
    same(tmux_key_command("a \"$b\" \\ #c"), "run-shell \"a \\\"\\$b\\\" \\\\ ##c\"", "a command of a key is quoted for tmux");
    tmux_copy_output_line(&line, "'cmd'");
    same(hydra_text_take(&line), "tmux pipe-pane -O -t \"$TMUX_PANE\" 'cmd' 2>/dev/null || :\n", "the launcher's line");
    says(tmux_attach_if(&guard), "[tmux][if-shell][-F][-t][=$1:][#{&&:#{==:#{HYDRA_PROJECT_ID},p},#{&&:#{==:#{HYDRA_HEAD_ID},h},#{==:#{HYDRA_INSTANCE_ID},i}}}]"
        "[attach-session -t '=$1:'][display-message -p 'Hydra attach refused: session identity changed']");
    free(guard.target); free(guard.condition); free(guard.attach);
}
int main(void) {
    call_cases(); environment_cases(); text_cases();
    if (failures) return 1;
    puts("hydra_tmux: calls, environment and texts passed");
    return 0;
}
