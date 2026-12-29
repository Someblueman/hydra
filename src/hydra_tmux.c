#include "hydra_tmux.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Stands for the call's number, which a copy of the call keeps elsewhere. */
static const char number[] = "";

#define CALL(...) ((struct tmux_call){.words = {__VA_ARGS__}})

char **tmux_argv(struct tmux_call *call) {
    size_t count = 0;
    call->argv[count++] = (char *)"tmux";
    if (call->socket && *call->socket) { call->argv[count++] = (char *)"-S"; call->argv[count++] = (char *)call->socket; }
    if (call->utf8) call->argv[count++] = (char *)"-u";
    for (size_t i = 0; i < TMUX_WORDS && call->words[i]; i++) call->argv[count++] = call->words[i] == number ? call->number : (char *)call->words[i];
    call->argv[count] = NULL;
    return call->argv;
}
static void add(struct tmux_call *call, const char *word) {
    size_t count = 0;
    while (count < TMUX_WORDS && call->words[count]) count++;
    if (count < TMUX_WORDS) call->words[count] = word;
}

/* --- the program and the server --- */

struct tmux_call tmux_version(void) { return CALL("-V"); }
bool tmux_recent(const char *version) {
    const char *digits = version ? strpbrk(version, "0123456789") : NULL;
    return digits && strtol(digits, NULL, 10) >= 3;
}
static const char *variable(const char *name) { const char *value = getenv(name); return value ? value : ""; }
bool tmux_inside(void) { return *variable("TMUX"); }
const char *tmux_own_pane(void) { return variable("TMUX_PANE"); }
/* TMUX is "<socket>,<process>,<session>". */
bool tmux_own_socket(char *socket, size_t size) {
    if (!hydra_text_copy(socket, size, variable("TMUX"))) return false;
    if (!*socket) return true;
    for (int i = 0; i < 2; i++) {
        char *comma = strrchr(socket, ',');
        if (!comma) return false;
        *comma = '\0';
    }
    return *socket == '/';
}
struct tmux_call tmux_ask(const char *target, const char *format) {
    return target ? CALL("display-message", "-p", "-t", target, format) : CALL("display-message", "-p", format);
}
struct tmux_call tmux_announce(const char *text) { return CALL("display-message", text); }
struct tmux_call tmux_option(const char *name, bool quiet) { return CALL("show-options", quiet ? "-gqv" : "-gv", name); }

/* --- sessions --- */

struct tmux_call tmux_sessions(const char *format) { return CALL("list-sessions", "-F", format); }
struct tmux_call tmux_has_session(const char *target) { return CALL("has-session", "-t", target); }
struct tmux_call tmux_new_session(const char *name, const char *directory, char *const settings[], size_t count, const char *command) {
    struct tmux_call call = CALL("new-session", "-d", "-s", name, "-c", directory);
    for (size_t i = 0; settings && i < count; i++) { add(&call, "-e"); add(&call, settings[i]); }
    if (command) add(&call, command);
    return call;
}
struct tmux_call tmux_end_session(const char *target) { return CALL("kill-session", "-t", target); }
struct tmux_call tmux_mark_head(const char *target, const char *head) { return CALL("set-option", "-t", target, "@hydra_head", head); }
struct tmux_call tmux_setting(const char *target, const char *name) { return CALL("show-environment", "-t", target, name); }
struct tmux_call tmux_set(const char *target, const char *name, const char *value) { return CALL("set-environment", "-t", target, name, value); }
struct tmux_call tmux_show(const char *target) { return CALL(tmux_inside() ? "switch-client" : "attach-session", "-t", target); }
struct tmux_call tmux_attach(const char *target) { return CALL("attach-session", "-t", target); }
struct tmux_guard tmux_guard(const char *id, const char *project, const char *head, const char *instance) {
    struct hydra_text target = {0}, condition = {0}, attach = {0};
    hydra_text_format(&target, "=%s:", id); hydra_text_format(&attach, "attach-session -t '=%s:'", id);
    hydra_text_format(&condition, "#{&&:#{==:#{HYDRA_PROJECT_ID},%s},#{&&:#{==:#{HYDRA_HEAD_ID},%s},#{==:#{HYDRA_INSTANCE_ID},%s}}}", project, head, instance);
    return (struct tmux_guard){hydra_text_take(&target), hydra_text_take(&condition), hydra_text_take(&attach)};
}
struct tmux_call tmux_attach_if(const struct tmux_guard *guard) {
    return CALL("if-shell", "-F", "-t", guard->target, guard->condition, guard->attach, "display-message -p 'Hydra attach refused: session identity changed'");
}
struct tmux_call tmux_leave(void) { return CALL("detach-client"); }

/* --- what a terminal shows --- */

struct tmux_call tmux_screen(const char *target, struct tmux_view view) {
    struct tmux_call call = CALL("capture-pane", "-p", "-t", target);
    call.utf8 = view.utf8;
    if (view.colours) add(&call, "-e");
    if (view.joined) add(&call, "-J");
    if (view.lines == TMUX_VISIBLE) return call;
    add(&call, "-S"); add(&call, number);
    /* The longest long long has 20 characters. */
    (void)!snprintf(call.number, sizeof(call.number), view.lines ? "-%lld" : "%lld", view.lines);
    return call;
}
struct tmux_call tmux_copy_output(const char *target, const char *command) { return CALL("pipe-pane", "-O", "-t", target, command); }
void tmux_copy_output_line(struct hydra_text *line, const char *quoted) { hydra_text_format(line, "tmux pipe-pane -O -t \"$TMUX_PANE\" %s 2>/dev/null || :\n", quoted); }
/* tmux expands formats and dates in the command. */
char *tmux_literal(const char *command) {
    struct hydra_text text = {0};
    for (const char *at = command; *at; at++) hydra_text_format(&text, *at == '#' || *at == '%' ? "%c%c" : "%c", *at, *at);
    return hydra_text_take(&text);
}
struct tmux_call tmux_enter_history(const char *target) { return CALL("copy-mode", "-u", "-t", target); }
struct tmux_call tmux_leave_history(const char *target) { return CALL("send-keys", "-t", target, "-X", "cancel"); }

/* --- typing --- */

struct tmux_call tmux_type(const char *target, const char *text) { return CALL("send-keys", "-t", target, "-l", "--", text); }
struct tmux_call tmux_press(const char *target, const char *key) { return CALL("send-keys", "-t", target, key); }
struct tmux_call tmux_keep_text(const char *name) { return CALL("load-buffer", "-b", name, "-"); }
struct tmux_call tmux_paste(const char *target, const char *name) { return CALL("paste-buffer", "-p", "-r", "-d", "-b", name, "-t", target); }
struct tmux_call tmux_drop_text(const char *name) { return CALL("delete-buffer", "-b", name); }

/* --- windows and panes --- */

struct tmux_call tmux_new_window(const char *target, const char *name, const char *directory) {
    return CALL("new-window", "-P", "-F", "#{window_id}", "-t", target, "-n", name, "-c", directory);
}
struct tmux_call tmux_only_window(const char *window) { return CALL("kill-window", "-a", "-t", window); }
struct tmux_call tmux_move_window(const char *window, const char *target) { return CALL("move-window", "-s", window, "-t", target); }
struct tmux_call tmux_select_window(const char *window) { return CALL("select-window", "-t", window); }
struct tmux_call tmux_rename_window(const char *window, const char *name) { return CALL("rename-window", "-t", window, name); }
struct tmux_call tmux_windows_from_zero(const char *target) { return CALL("set-option", "-t", target, "base-index", "0"); }
struct tmux_call tmux_panes_from_zero(const char *target) { return CALL("set-window-option", "-t", target, "pane-base-index", "0"); }
struct tmux_call tmux_mark_layout(const char *window, const char *layout) { return CALL("set-window-option", "-t", window, "@hydra_layout", layout); }
struct tmux_call tmux_arrange(const char *window, const char *layout) { return CALL("select-layout", "-t", window, layout); }
struct tmux_call tmux_panes(enum tmux_among among, const char *target, const char *format) {
    struct tmux_call call = CALL("list-panes");
    if (among != TMUX_OF_WINDOW) add(&call, among == TMUX_OF_SESSION ? "-s" : "-a");
    if (target) { add(&call, "-t"); add(&call, target); }
    if (format) { add(&call, "-F"); add(&call, format); }
    return call;
}
struct tmux_call tmux_split(const char *target, const char *direction, const char *directory) { return CALL("split-window", direction, "-t", target, "-c", directory); }
struct tmux_call tmux_split_part(const char *pane, const char *direction, const char *directory, bool old) {
    return CALL("split-window", "-P", "-F", TMUX_PANE_ID, old ? "-p" : "-l", old ? "30" : "30%", "-t", pane, direction, "-c", directory);
}
struct tmux_call tmux_only_pane(const char *pane) { return CALL("kill-pane", "-a", "-t", pane); }
struct tmux_call tmux_select_pane(const char *pane) { return CALL("select-pane", "-t", pane); }
struct tmux_call tmux_title_pane(const char *pane, const char *title) { return CALL("select-pane", "-t", pane, "-T", title); }
struct tmux_call tmux_pane_rows(const char *pane, const char *rows) { return CALL("resize-pane", "-t", pane, "-y", rows); }
struct tmux_call tmux_join_pane(const char *pane, const char *target) { return CALL("join-pane", "-s", pane, "-t", target); }
struct tmux_call tmux_return_pane(const char *pane, const char *target) { return CALL("join-pane", "-d", "-s", pane, "-t", target); }
struct tmux_call tmux_break_pane(const char *pane, const char *target) { return CALL("break-pane", "-d", "-s", pane, "-t", target); }

/* --- keys --- */

struct tmux_call tmux_bind(const char *key, const char *condition, const char *command, const char *otherwise) {
    return CALL("bind-key", "-T", "root", key, "if-shell", condition, command, otherwise);
}
struct tmux_call tmux_unbind(const char *key) { return CALL("unbind-key", "-T", "root", key); }
/* tmux reads the command inside double quotes and expands "#" formats. */
char *tmux_key_command(const char *command) {
    struct hydra_text bound = {0};
    hydra_text_add(&bound, "run-shell \"");
    for (const char *at = command; *at; at++) hydra_text_format(&bound, "%s%c", strchr("\\\"$", *at) ? "\\" : *at == '#' ? "#" : "", *at);
    hydra_text_add(&bound, "\"");
    return hydra_text_take(&bound);
}
