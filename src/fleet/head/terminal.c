#define _XOPEN_SOURCE 700
#include "fleet/head/helper.h"
#include "fleet/head/start.h"
#include "fleet/agent/agent.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/state/sessions.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/support/tmux.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* --- panes --- */

bool terminal_target(const char *session, const char *place, char target[F_TMUX_TARGET]) { return !f_format(target, F_TMUX_TARGET, "=%s:%s", session, place); }
bool terminal_type(const char *target, const char *line) {
    struct hydra_text text = {0}; size_t length = strlen(line); char *whole; bool typed;
    /* tmux takes a ";" at the end for its own. */
    bool ends = length && line[length - 1] == ';';
    hydra_text_format(&text, "%.*s%s", (int)(ends ? length - 1 : length), line, ends ? "\\;" : "");
    whole = hydra_text_take(&text);
    typed = whole && terminal_do(tmux_type(target, whole)) && terminal_do(tmux_press(target, "Enter"));
    free(whole);
    return typed;
}
char *terminal_split(const char *pane, const char *direction, const char *directory) {
    char *made = terminal_ask(tmux_split_part(pane, direction, directory, false));
    return made ? made : terminal_ask(tmux_split_part(pane, direction, directory, true));
}
bool terminal_show(const char *session) {
    char target[F_TMUX_TARGET]; struct tmux_call call;
    if (!f_session_target(session, target)) return false;
    call = tmux_show(target);
    return !helper_run(tmux_argv(&call));
}

/* --- its version --- */

static int not_ready(const char *what, const char *next) { fprintf(stderr, "Error: %s\nNext: %s\n", what, next); return -1; }
/* major * 1000 + minor; -1 and why without a tmux that says it. */
static int version_number(void) {
    char *path = agent_executable("tmux", false), *text = path ? terminal_ask(tmux_version()) : NULL; const char *digits; int number;
    bool installed = path; free(path);
    if (!installed) return not_ready("tmux is not installed or not on PATH", "install tmux 3.0 or newer (apt/brew), then run hydra doctor");
    if (!text || !*text) { free(text); return not_ready("tmux is on PATH but 'tmux -V' failed", "install a working tmux 3.0 or newer, then run hydra doctor"); }
    digits = text + strcspn(text, "0123456789");
    if (!*digits) { fprintf(stderr, "Error: cannot determine the tmux version from '%s'\nNext: install tmux 3.0 or newer, then run hydra doctor\n", text); number = -1; }
    else {
        const char *dot = digits + strspn(digits, "0123456789");
        number = atoi(digits) * 1000 + (*dot == '.' ? atoi(dot + 1) : 0);
        if (number < 3000) { fprintf(stderr, "Error: tmux version %s is too old (need >= 3.0)\nNext: upgrade tmux to 3.0 or newer, then run hydra doctor\n", digits); number = -1; }
    }
    free(text);
    return number;
}
bool terminal_ready(void) { return version_number() > 0; }

/* --- the name of the session --- */

/* An active head of any project has this name on record: after tmux ended its
 * session can come back under it. except is the directory of one that may. */
static bool recorded_in(const char *heads, const char *name, const char *except) {
    struct f_names rows; char head[F_PATH]; bool found = false;
    if (!f_names_load(&rows, heads, "head_")) return true;
    for (size_t i = 0; !found && i < rows.count; i++)
        found = !f_path(head, sizeof(head), heads, rows.names[i]) && strcmp(head, except) && f_record_is(head, "session", name) && !f_record_is(head, "desired-state", "stopped");
    f_names_free(&rows);
    return found;
}
static bool recorded(const char *name, const char *except) {
    struct f_names projects; char root[F_PATH], heads[F_PATH]; bool found = false;
    if (f_path(root, sizeof(root), f_state_root(), "projects") || !f_names_load(&projects, root, "")) return true;
    for (size_t i = 0; !found && i < projects.count; i++) found = !f_format(heads, sizeof(heads), "%s/%s/heads", root, projects.names[i]) && recorded_in(heads, name, except);
    f_names_free(&projects);
    return found;
}
static bool taken(const char *name, const char *except) {
    char target[F_TMUX_TARGET];
    return !f_session_target(name, target) || terminal_do(tmux_has_session(target)) || recorded(name, except);
}
/* One try: a name that another command holds is taken. */
static bool reserve(const char *name) { return f_lock_tries(name, "session name", 1); }
static int numbered(char session[256], const char *base, int number) {
    if (!number) return f_copy(session, 256, base);
    return f_format(session, 256, "%s_%d", base, number);
}
bool terminal_reserve(struct start *start) {
    char base[200], *at;
    if (f_copy(base, sizeof(base), start->branch)) { fputs("Error: the branch name is too long for a tmux session\n", stderr); return false; }
    for (at = base; *at; at++) if (!isalnum((unsigned char)*at) && *at != '_' && *at != '-') *at = '_';
    for (int number = 0; number <= 100; number++) {
        if (numbered(start->session, base, number)) return false;
        if (!reserve(start->session)) continue;
        if (!taken(start->session, start->head.directory)) return true;
        f_unlock(start->session);
    }
    return !f_format(start->session, sizeof(start->session), "%s_%lld", base, (long long)time(NULL)) && reserve(start->session);
}

/* --- what every window is told --- */

enum { TOLD = 7 };
struct told { char *pairs[TOLD]; };
static void told_free(struct told *told) { for (size_t i = 0; i < TOLD; i++) free(told->pairs[i]); }
static char *pair(const char *name, const char *value, const char *more) {
    struct hydra_text text = {0};
    hydra_text_format(&text, "%s=%s%s", name, value, more);
    return hydra_text_take(&text);
}
static bool tell(struct told *told, const struct start *start) {
    const char *const rows[TOLD][3] = {{"HYDRA_PROJECT_ID", start->head.project, ""}, {"HYDRA_HEAD_ID", start->head.id, ""}, {"HYDRA_INSTANCE_ID", start->instance, ""},
        {"HYDRA_BRANCH", start->branch, ""}, {"HYDRA_WORKTREE", start->tree, ""}, {"HYDRA_STATE_DIR", start->head.directory, ""}, {"HYDRA_TASK_FILE", start->head.directory, "/task"}};
    bool whole = true;
    for (size_t i = 0; i < TOLD; i++) if (!(told->pairs[i] = pair(rows[i][0], rows[i][1], rows[i][2]))) whole = false;
    return whole;
}

/* --- the launcher --- */

static void add_quoted(struct hydra_text *text, const char *before, const char *value, const char *after) {
    char *quoted = f_quote(value);
    if (quoted) { hydra_text_add(text, before); hydra_text_add(text, quoted); hydra_text_add(text, after); } else text->failed = true;
    free(quoted);
}
static void add_told(struct hydra_text *text, const struct told *told) {
    for (size_t i = 0; i < TOLD; i++) {
        const char *value = strchr(told->pairs[i], '=') + 1;
        hydra_text_format(text, "%.*s", (int)(value - told->pairs[i]), told->pairs[i]); add_quoted(text, "", value, "\n");
    }
    hydra_text_add(text, "export");
    for (size_t i = 0; i < TOLD; i++) hydra_text_format(text, " %.*s", (int)strcspn(told->pairs[i], "="), told->pairs[i]);
    hydra_text_add(text, "\n");
}
static size_t characters(const char *text) {
    size_t count = 0;
    for (; *text; text++) if (((unsigned char)*text & 0xC0) != 0x80) count++;
    return count;
}
/* What it is, on one line of 80 columns if it fits. */
static void add_banner(struct hydra_text *text, const struct start *start, const char *label) {
    const char *slash = strrchr(start->repository, '/'), *repository = slash ? slash + 1 : start->repository; struct hydra_text head = {0}, place = {0}; char *title, *where;
    hydra_text_format(&head, "Hydra head %s", start->branch); hydra_text_format(&place, "repo %s", repository);
    title = hydra_text_take(&head); where = hydra_text_take(&place);
    if (!title || !where) text->failed = true;
    else {
        bool fits = characters(title) + characters(label) + characters(where) + 6 <= 78;
        hydra_text_add(text, "case \"${LC_ALL:-${LC_CTYPE:-${LANG:-}}}\" in\n    *[Uu][Tt][Ff]-8*|*[Uu][Tt][Ff]8*) _hydra_sep=' · ' ;;\n    *) _hydra_sep=' | ' ;;\nesac\n");
        if (fits) add_quoted(text, "printf '%s%s%s%s%s\\n' ", title, " \"$_hydra_sep\" "); else add_quoted(text, "printf '%s\\n' ", title, "\nprintf '%s%s%s\\n' ");
        add_quoted(text, "", label, " \"$_hydra_sep\" "); add_quoted(text, "", where, "\n");
    }
    free(title); free(where);
    head = (struct hydra_text){0};
    hydra_text_format(&head, "Details: hydra provenance %s", start->branch);
    if ((title = hydra_text_take(&head))) add_quoted(text, "printf '%s\\n' ", title, "\nunset _hydra_sep\n"); else text->failed = true;
    free(title);
}
static void add_agent(struct hydra_text *text, const struct start *start, const char *label, const char *command) {
    char exit_file[F_PATH], *listening = listen_line(start);
    if (!listening || f_path(exit_file, sizeof(exit_file), start->record, "agent-exit")) { text->failed = true; free(listening); return; }
    hydra_text_add(text, "# The agent owns the terminal: Ctrl-C reaches only the agent, Ctrl-Z is\n"
        "# ignored, and this pane returns to a shell when the agent exits.\n"
        "# The instance's agent-exit record (\"<status> <epoch>\") says that it left:\n"
        "# starting clears an earlier one, and it is renamed into place when written.\n");
    add_quoted(text, "_hydra_exit=", exit_file, "\n[ -z \"$_hydra_exit\" ] || rm -f \"$_hydra_exit\"\ntrap '' TSTP\ntrap : INT\nset -m 2>/dev/null || :\n");
    hydra_text_add(text, listening); hydra_text_add(text, command);
    hydra_text_add(text, "\n_hydra_status=$?\ntrap - INT TSTP\n"
        "if [ -n \"$_hydra_exit\" ] && _hydra_tmp=\"$(mktemp \"${_hydra_exit%/*}/.hydra-tmp.XXXXXX\" 2>/dev/null)\"; then\n"
        "    { printf '%s %s\\n' \"$_hydra_status\" \"$(date +%s)\" > \"$_hydra_tmp\" && mv -f \"$_hydra_tmp\" \"$_hydra_exit\"; } 2>/dev/null || rm -f \"$_hydra_tmp\"\nfi\n");
    add_quoted(text, "printf 'Hydra: %s exited with status %s; this pane is now a shell for head %s.\\n' ", label, " \"$_hydra_status\" ");
    add_quoted(text, "", start->branch, "\nunset _hydra_status _hydra_exit _hydra_tmp\n");
    free(listening);
}
/* What tmux would have started in this pane. */
static void add_shell(struct hydra_text *text) {
    char *set = terminal_ask(tmux_option("default-shell", false)), *command = terminal_ask(tmux_option("default-command", true));
    const char *own = getenv("SHELL"), *shell = set && *set && !access(set, X_OK) ? set : own && *own && !access(own, X_OK) ? own : "/bin/sh";
    add_quoted(text, "exec ", shell, "");
    if (command && *command) add_quoted(text, " -c ", command, "\n"); else hydra_text_add(text, " -l\n");
    free(set); free(command);
}
/* A script that the first pane runs. Nothing is typed into the user's shell or
 * kept in its history. */
static bool write_launcher(const struct start *start, const struct told *told, const char *command, const char *path) {
    struct hydra_text text = {0}; char label[80], *whole; bool written;
    if (f_format(label, sizeof(label), start->profile.agent ? "agent %s" : "no agent", start->profile.name)) return false;
    hydra_text_format(&text, "#!/bin/sh\n# Hydra head launcher for %s. Identity and paths: hydra provenance %s\n", start->branch, start->branch);
    add_told(&text, told);
    add_quoted(&text, "cd ", start->tree, " 2>/dev/null || printf 'Hydra: worktree %s is unavailable\\n' "); add_quoted(&text, "", start->tree, " >&2\n");
    add_banner(&text, start, label);
    if (command && *command) add_agent(&text, start, label, command);
    add_shell(&text);
    whole = hydra_text_take(&text);
    written = whole && !f_write(path, whole, strlen(whole), true) && !chmod(path, 0700);
    free(whole);
    if (!written) fprintf(stderr, "Error: Failed to write head launcher %s\n", path);
    return written;
}

/* --- the session --- */

/* macOS refuses a terminal device for a moment when several are opened at once;
 * nothing is left of a refused session. */
static bool new_session(struct tmux_call call) {
    for (int attempt = 1;; attempt++) {
        char *complaint; bool made = terminal_try(call, &complaint), again = !made && attempt < 3 && complaint && strstr(complaint, "fork failed: Device not configured");
        if (!made && !again && complaint && *complaint) fputs(complaint, stderr);
        free(complaint);
        if (!again) return made;
        f_pause(1000);
    }
}
/* session:0.0 is the first pane, also when the user's tmux counts from 1. */
static bool number_from_zero(const char *session, const char *target) {
    char from[F_TMUX_TARGET], to[F_TMUX_TARGET], *window = terminal_ask(tmux_ask(target, TMUX_WINDOW_NUMBER));
    bool done = window && terminal_do(tmux_windows_from_zero(target)) &&
        terminal_do(tmux_panes_from_zero(target)) && terminal_target(session, window, from) && terminal_target(session, "0", to) &&
        (!strcmp(window, "0") || terminal_do(tmux_move_window(from, to)));
    free(window);
    return done;
}
/* tmux before 3.2 cannot give the first pane an environment; the launcher sets
 * it there as well. */
static bool set_environment(const struct told *told, const char *target) {
    for (size_t i = 0; i < TOLD; i++) {
        char *copy = strdup(told->pairs[i]), *value = copy ? strchr(copy, '=') : NULL; bool set;
        if (value) *value++ = '\0';
        set = value && terminal_do(tmux_set(target, copy, value));
        free(copy);
        if (!set) return false;
    }
    return true;
}
static bool make_session(const struct start *start, const struct told *told, const char *command, const char *target) {
    int version = version_number(); bool made;
    if (version < 0) return false;
    if (!new_session(tmux_new_session(start->session, start->tree, told->pairs, version >= 3002 ? TOLD : 0, command))) return false;
    made = (version >= 3002 || set_environment(told, target)) && number_from_zero(start->session, target);
    if (!made) terminal_close(start);
    return made;
}
static bool can_open(const struct start *start) {
    struct stat info;
    if (stat(start->tree, &info) || !S_ISDIR(info.st_mode)) fprintf(stderr, "Error: Directory does not exist: %s\n", start->tree);
    else if (f_session_there(start->session, start->head.project)) fprintf(stderr, "Error: Session already exists: %s\n", start->session);
    else return true;
    return false;
}
bool terminal_open(const struct start *start, const char *command) {
    struct told told = {{NULL}}; struct hydra_text line = {0}; char launcher[F_PATH], target[F_TMUX_TARGET], *run = NULL; bool opened;
    opened = !f_path(launcher, sizeof(launcher), start->record, "launcher") && f_session_target(start->session, target) && tell(&told, start) && write_launcher(start, &told, command, launcher) && can_open(start);
    if (opened) add_quoted(&line, "exec /bin/sh ", launcher, "");
    opened = opened && (run = hydra_text_take(&line)) && make_session(start, &told, run, target);
    /* Lists of sessions show an option, not the environment. */
    if (opened) (void)terminal_do(tmux_mark_head(target, start->head.id));
    free(run); told_free(&told);
    return opened;
}
void terminal_close(const struct start *start) {
    char target[F_TMUX_TARGET];
    if (f_session_target(start->session, target)) (void)terminal_do(tmux_end_session(target));
}
