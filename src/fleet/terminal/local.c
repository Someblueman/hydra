#include "fleet/terminal/terminal.h"
#include "fleet/head/helper.h"
#include "fleet/head/start.h"
#include "fleet/messages/messages.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/state/sessions.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra fleet-local ACTION BRANCH INSTANCE [ARGUMENT]: what another computer
 * does to one head of this one (transport/server.c, cli.c). It names the
 * instance it saw, and an instance that was replaced since is left alone. */
#define LOCAL_MESSAGE 32768U
#define LOCAL_LINES 2000
#define USAGE "use hydra fleet help"

static const struct f_caller by = {.command = "fleet-local", .json = true};
struct local { const char *branch, *instance, *argument; struct f_head head; char session[256], target[F_TMUX_TARGET]; };

static void answer(struct hydra_text *data) {
    char *whole = hydra_text_take(data);
    if (whole) printf("{\"schema_version\":1,\"ok\":true,\"command\":\"fleet-local\",\"data\":{%s}}\n", whole); else (void)f_say_failed(&by);
    free(whole);
}
static void add(struct hydra_text *data, const char *name, const char *value) {
    hydra_text_format(data, "%s\"%s\":", data->length ? "," : "", name); f_add_json(data, value);
}
static bool offline(const char *message) { return f_say_no(&by, "offline", "inspect remote lifecycle", "%s", message); }

/* The inbox is durable, so a stopped head takes messages too. */
static bool local_send(const struct local *local) {
    char id[MESSAGE_ID]; struct hydra_text data = {0};
    if (!*local->argument || strlen(local->argument) > LOCAL_MESSAGE) return f_say_no(&by, "invalid_input", USAGE, "a message of 1 to %u bytes is required", LOCAL_MESSAGE);
    if (message_send(&(struct message_draft){local->branch, local->argument, "remote", "note", "inbox"}, id)) return f_say_no(&by, "io_failed", "inspect the head with hydra fleet doctor", "the message could not be queued");
    add(&data, "branch", local->branch); add(&data, "instance", local->instance); add(&data, "message_id", id); hydra_text_add(&data, ",\"queued\":true");
    answer(&data);
    return true;
}
/* What tmux calls the session, for a client that attaches in a second call. */
static char *session_id(const struct local *local) {
    char *id = terminal_ask((const char *const[]){"display-message", "-p", "-t", local->target, "#{session_id}", NULL});
    if (id && *id) return id;
    free(id);
    (void)offline("head session identity is not available");
    return NULL;
}
static bool local_session(const struct local *local) {
    char *id = session_id(local); struct hydra_text data = {0};
    if (!id) return false;
    add(&data, "session", local->session); add(&data, "session_id", id); answer(&data);
    free(id);
    return true;
}
/* One command queue of the target's server checks the identity and attaches: a
 * server or session that replaced it has to match all three values before it can
 * receive input. */
static int local_attach(const struct local *local) {
    struct hydra_text guard = {0}, attach = {0}, target = {0}; char *id = session_id(local), *argv[9]; int status = 1;
    if (!id) return 1;
    hydra_text_format(&guard, "#{&&:#{==:#{HYDRA_PROJECT_ID},%s},#{&&:#{==:#{HYDRA_HEAD_ID},%s},#{==:#{HYDRA_INSTANCE_ID},%s}}}", local->head.project, local->head.id, local->instance);
    hydra_text_format(&attach, "attach-session -t '=%s:'", id); hydra_text_format(&target, "=%s:", id);
    free(id);
    argv[0] = (char *)"tmux"; argv[1] = (char *)"if-shell"; argv[2] = (char *)"-F"; argv[3] = (char *)"-t"; argv[4] = hydra_text_take(&target); argv[5] = hydra_text_take(&guard); argv[6] = hydra_text_take(&attach);
    argv[7] = (char *)"display-message -p 'Hydra attach refused: session identity changed'"; argv[8] = NULL;
    if (argv[4] && argv[5] && argv[6]) status = helper_run(argv);
    free(argv[4]); free(argv[5]); free(argv[6]);
    return status;
}

/* The last lines of text, whose lines lose the blanks at their end and which
 * loses the empty lines at its end: the rows below the cursor of a fresh
 * terminal would push out what it says. */
static char *last_lines(char *text, long most) {
    char *out = text, *at = text; long lines = 0;
    while (*at) {
        size_t length = strcspn(at, "\n"), kept = length; bool more = at[length];
        while (kept && at[kept - 1] == ' ') kept--;
        memmove(out, at, kept); out += kept; at += length + more;
        if (more) *out++ = '\n';
    }
    while (out > text && out[-1] == '\n') out--;
    *out = '\0';
    while (out > text && (out[-1] != '\n' || ++lines < most)) out--;
    return out;
}
static bool local_tail(const struct local *local) {
    char target[F_TMUX_TARGET], *text, *end; struct hydra_text data = {0}; long lines = *local->argument ? strtol(local->argument, &end, 10) : 50;
    if (*local->argument && (*end || strspn(local->argument, "0123456789") != strlen(local->argument) || lines < 1 || lines > LOCAL_LINES)) return f_say_no(&by, "invalid_input", USAGE, "lines must be 1 to %d", LOCAL_LINES);
    /* -u: the requests of a fleet client run in the C locale, where tmux would
     * replace every character outside ASCII. */
    text = terminal_target(local->session, "0.0", target) ? terminal_text((const char *const[]){"-u", "capture-pane", "-t", target, "-p", "-J", "-S", "-2000", NULL}) : NULL;
    if (!text) return offline("the terminal could not be read");
    add(&data, "branch", local->branch); add(&data, "instance", local->instance); add(&data, "text", last_lines(text, lines)); answer(&data);
    free(text);
    return true;
}
static bool local_signal(const struct local *local) {
    char target[F_TMUX_TARGET]; struct hydra_text data = {0};
    if (*local->argument && strcmp(local->argument, "INT")) return f_say_no(&by, "unsupported_signal", "use workflow cancel for workflow cancellation", "only foreground interrupt (INT) is supported");
    if (!terminal_target(local->session, "0.0", target) || !terminal_do((const char *const[]){"send-keys", "-t", target, "C-c", NULL})) return offline("the terminal did not take the interrupt");
    add(&data, "instance", local->instance); hydra_text_add(&data, ",\"signal\":\"INT\",\"delivered\":true"); answer(&data);
    return true;
}

/* Whether the head can be acted on; under the lock of the project's state.
 * Attaching checks the identity itself, in one step with the attach. */
static bool live(struct local *local, bool attach) {
    bool there;
    f_record_copy(local->head.directory, "session", local->session, sizeof(local->session));
    if (!f_record_is(local->head.directory, "desired-state", "running")) return f_say_no(&by, "stopped_head", "refresh remote lifecycle", "head is not desired running");
    there = *local->session && f_session_target(local->session, local->target) &&
        (attach ? terminal_do((const char *const[]){"has-session", "-t", local->target, NULL}) : f_session_there(local->session, local->head.project));
    return there || offline("head session is not live");
}
static bool act(struct local *local, const char *action) {
    static const struct { const char *name; bool (*run)(const struct local *local); } actions[] = {{"session", local_session}, {"signal", local_signal}, {"cancel", local_signal}, {"tail", local_tail}};
    if (!strcmp(action, "send")) return local_send(local);
    if (!live(local, false)) return false;
    for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); i++) if (!strcmp(action, actions[i].name)) return actions[i].run(local);
    return false;
}
static bool current(struct local *local, const char *action, char instance[64]) {
    f_record_copy(local->head.directory, "current-instance", instance, 64);
    /* A message or a look needs no observed instance; - takes the current one. */
    if (!strcmp(local->instance, "-") && (!strcmp(action, "send") || !strcmp(action, "tail"))) local->instance = instance;
    return (f_valid_id(instance, "instance_") && !strcmp(local->instance, instance)) || f_say_no(&by, "stale_instance", "refresh fleet list before acting", "head instance changed");
}
int fleet_local_command(int argc, char **argv) {
    static const char *const actions[] = {"session", "attach", "signal", "cancel", "send", "tail", NULL};
    struct local local; char lock[96], instance[64]; bool attach, done;
    if (argc < 3 || argc > 4 || !f_listed(actions, argv[0])) { (void)f_say_no(&by, "invalid_input", USAGE, "expected action, branch, instance, and optional argument"); return 1; }
    local = (struct local){.branch = argv[1], .instance = argv[2], .argument = argc == 4 ? argv[3] : ""};
    if (!f_head_of_branch(local.branch, &local.head) || f_format(lock, sizeof(lock), "state_%s", local.head.project)) { (void)f_say_no(&by, "unknown_head", "refresh fleet list before acting", "no Hydra head for branch '%s'", local.branch); return 1; }
    if (!f_lock(lock, "fleet head action")) { (void)f_say_no(&by, "state_busy", "try again", "another command keeps the project's state"); return 1; }
    attach = !strcmp(argv[0], "attach");
    done = current(&local, argv[0], instance) && (attach ? live(&local, true) : act(&local, argv[0]));
    f_unlock(lock);
    if (attach && done) return local_attach(&local);
    return done ? 0 : 1;
}
