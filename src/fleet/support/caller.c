#include "fleet/support/caller.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define LOCK_TRIES 200L

bool f_say_no(const struct f_caller *caller, const char *code, const char *recovery, const char *format, ...) {
    struct hydra_text text = {0}; char *message; va_list values;
    if (caller->quiet) return false;
    va_start(values, format);
    hydra_text_values(&text, format, values);
    va_end(values);
    message = hydra_text_take(&text);
    (void)f_refuse(caller->json, caller->command, code, message ? message : code, recovery);
    free(message);
    return false;
}
bool f_say_failed(const struct f_caller *caller) {
    return f_say_no(caller, "write_failed", "check the free space and permissions of HYDRA_HOME, then look at the record again", "the %s record could not be read or saved", caller->command);
}
void f_say_data(const struct f_caller *caller, const char *action) {
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"%s %s\",\"data\":", caller->command, action);
}

static bool is_set(const char *name) { const char *value = getenv(name); return value && *value; }
bool f_by_user(const struct f_caller *caller, const char *action, const char *next) {
    const char *allowed = getenv("HYDRA_PLAN_ALLOW_AGENT"); bool head = is_set("HYDRA_HEAD_ID") || is_set("HYDRA_INSTANCE_ID"); struct hydra_text text = {0}; char *recovery;
    if ((!head && !is_set("HYDRA_WORKFLOW_STEP")) || (allowed && !strcmp(allowed, "1"))) return true;
    hydra_text_format(&text, "%s; experts can set HYDRA_PLAN_ALLOW_AGENT=1", next);
    recovery = hydra_text_take(&text);
    (void)f_say_no(caller, "agent_environment", recovery ? recovery : next, "refusing to %s from inside %s: the user approves plans", action,
        head ? "an agent's head (HYDRA_HEAD_ID or HYDRA_INSTANCE_ID is set)" : "a step of a run (HYDRA_WORKFLOW_STEP is set)");
    free(recovery);
    return false;
}

bool f_wants_json(int argc, char **argv) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], "--json") || !strcmp(argv[i], "-j")) return true;
    return false;
}
void f_caller_json(struct f_caller *caller, int *argc, char **argv) {
    int kept = 0, at = 0;
    for (; at < *argc && strcmp(argv[at], "--"); at++) {
        if (!strcmp(argv[at], "--json") || !strcmp(argv[at], "-j")) caller->json = true;
        else argv[kept++] = argv[at];
    }
    while (at < *argc) argv[kept++] = argv[at++];
    *argc = kept;
}
static bool bad_option(const struct f_caller *caller, const char *format, const char *what) {
    struct hydra_text text = {0}; char *help; bool result;
    hydra_text_format(&text, "run hydra %s --help", caller->command);
    help = hydra_text_take(&text);
    result = f_say_no(caller, "invalid_input", help ? help : "", format, what);
    free(help);
    return result;
}
static bool number_read(const char *text, const struct f_option *option) {
    if (!*text || strlen(text) > 18 || strspn(text, "0123456789") != strlen(text)) return false;
    *option->number = strtoll(text, NULL, 10);
    return *option->number >= option->least && *option->number <= option->most;
}
static bool must_be_one_of(const struct f_caller *caller, const struct f_option *option) {
    struct hydra_text text = {0}; char *list; bool result;
    hydra_text_format(&text, "%s must be ", option->name);
    for (size_t i = 0; option->words[i]; i++) hydra_text_format(&text, "%s%s", !i ? "" : option->words[i + 1] ? ", " : " or ", option->words[i]);
    list = hydra_text_take(&text);
    result = bad_option(caller, "%s", list ? list : option->name);
    free(list);
    return result;
}
static bool option_value(const struct f_caller *caller, const struct f_option *option, const char *value) {
    char rule[96];
    if (option->words) { *option->text = value; return f_listed(option->words, value) || must_be_one_of(caller, option); }
    if (option->text) { *option->text = value; return *value || bad_option(caller, "%s requires a value", option->name); }
    if (number_read(value, option)) return true;
    return !f_format(rule, sizeof(rule), "%s must be an integer between %" PRId64 " and %" PRId64, option->name, option->least, option->most) && bad_option(caller, "%s", rule);
}
int f_option_take(const struct f_caller *caller, const struct f_option *options, int argc, char **argv) {
    const struct f_option *option = options;
    while (option->name && strcmp(option->name, argv[0])) option++;
    if (!option->name) return bad_option(caller, "unknown option '%s'", argv[0]), 0;
    if (option->flag) { *option->flag = true; return 1; }
    return option_value(caller, option, argc > 1 ? argv[1] : "") ? 2 : 0;
}
bool f_options_until(const struct f_caller *caller, const struct f_option *options, int argc, char **argv, int *used) {
    int at = 0, taken;
    for (; at < argc && strcmp(argv[at], "--"); at += taken) if (!(taken = f_option_take(caller, options, argc - at, argv + at))) return false;
    *used = at;
    return true;
}
bool f_options_among(const struct f_caller *caller, const struct f_option *options, int *argc, char **argv) {
    int kept = 0, at = 0, taken;
    while (at < *argc && strcmp(argv[at], "--")) {
        if (argv[at][0] != '-' || !argv[at][1]) { argv[kept++] = argv[at++]; continue; }
        if (!(taken = f_option_take(caller, options, *argc - at, argv + at))) return false;
        at += taken;
    }
    while (++at < *argc) argv[kept++] = argv[at];
    *argc = kept;
    return true;
}
bool f_options(const struct f_caller *caller, const struct f_option *options, int argc, char **argv) {
    int used = 0;
    return f_options_until(caller, options, argc, argv, &used) && (used >= argc || bad_option(caller, "unknown option '%s'", argv[used]));
}

bool f_record_name(const char *name) {
    return *name >= 'a' && *name <= 'z' && strlen(name) < F_RECORD_NAME && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") == strlen(name) &&
        !strstr(name, "__") && !strstr(name, "--");
}
bool f_caller_project(struct f_caller *caller) {
    const char *recovery = "run hydra init inside the repository"; struct stat st;
    if (!f_project_id(caller->project)) return f_say_no(caller, "not_initialized", recovery, "Hydra project identity is unavailable");
    if (f_format(caller->records, F_PATH, "%s/projects/%s", f_state_root(), caller->project) || stat(caller->records, &st) || !S_ISDIR(st.st_mode))
        return f_say_no(caller, "not_initialized", recovery, "Hydra project state is missing");
    f_record_copy(caller->records, "repo-root", caller->repository, F_PATH);
    return true;
}
static bool lock_name(const struct f_caller *caller, const char *kind, const char *name, char lock[192]) { return !f_format(lock, 192, "%s_%s_%s", kind, caller->project, name); }
bool f_caller_lock(const struct f_caller *caller, const char *kind, const char *name) {
    char lock[192], path[F_PATH], what[96]; const char *text = getenv("HYDRA_POOL_LOCK_TRIES"); long tries = LOCK_TRIES;
    if (text && *text && strlen(text) < 9 && strspn(text, "0123456789") == strlen(text)) tries = strtol(text, NULL, 10);
    return f_record_make(f_home, "locks") && lock_name(caller, kind, name, lock) && !f_format(path, sizeof(path), "%s/locks/%s.lock", f_home, lock) &&
        !f_format(what, sizeof(what), "%s %s", kind, name) && f_lock_at(path, what, tries);
}
void f_caller_unlock(const struct f_caller *caller, const char *kind, const char *name) {
    char lock[192];
    if (lock_name(caller, kind, name, lock)) f_unlock(lock);
}

bool f_caller_hydra(const struct f_caller *caller, const char *const arguments[], char **answer) {
    static const char enter[] = "cd \"$1\" && shift && exec \"$@\"";
    char *argv[16] = {(char *)"sh", (char *)"-c", (char *)enter, (char *)"sh", (char *)caller->repository, (char *)f_hydra}; size_t at = 6;
    struct f_capture cap = {0}; bool done;
    while (*arguments && at < 14) argv[at++] = (char *)*arguments++;
    if (caller->json) argv[at] = (char *)"--json";
    done = !f_run(argv, NULL, 0, 600, &cap) && !cap.status;
    if (done) { *answer = cap.out; cap.out = NULL; }
    else if (!caller->quiet) { if (cap.out) fputs(cap.out, stdout); if (cap.err) fputs(cap.err, stderr); }
    f_capture_free(&cap);
    return done;
}
/* hydra adapter workflow-path finds workflow files and checks that they are trusted. */
char *f_caller_workflow(const struct f_caller *caller, const char *name) {
    const char *const ask[] = {"adapter", "workflow-path", name, NULL}; char *answer = NULL;
    if (!f_caller_hydra(caller, ask, &answer)) return NULL;
    answer[strcspn(answer, "\n")] = '\0';
    return answer;
}

static int output(const char *directory, const char *name) {
    char path[F_PATH];
    return f_path(path, sizeof(path), directory, name) ? -1 : open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
}
static void become(const struct f_caller *caller, char *const argv[], const int streams[2]) {
    signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL); signal(SIGHUP, SIG_DFL); signal(SIGPIPE, SIG_DFL);
    if (chdir(caller->repository) || dup2(streams[0], STDOUT_FILENO) < 0 || dup2(streams[1], STDERR_FILENO) < 0) _exit(126);
    execvp(argv[0], argv);
    _exit(127);
}
pid_t f_caller_start(const struct f_caller *caller, char *const argv[], const char *directory) {
    int streams[2] = {output(directory, "stdout"), output(directory, "stderr")}; pid_t child = -1;
    if (streams[0] >= 0 && streams[1] >= 0) {
        (void)fflush(stdout);
        child = fork();
        if (!child) become(caller, argv, streams);
    }
    for (int i = 0; i < 2; i++) if (streams[i] >= 0) close(streams[i]);
    return child;
}
int f_exit_code(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status); }
