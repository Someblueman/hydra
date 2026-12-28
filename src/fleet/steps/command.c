#define _XOPEN_SOURCE 700
#include "fleet/agent/agent.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* --- the command line --- */

struct words { char **items; size_t count, room; bool failed; };
static void word(struct words *words, const char *text) {
    char *copy = words->failed ? NULL : strdup(text);
    /* One more for the NULL at the end. */
    if (!copy || wdr_grow((void **)&words->items, &words->room, words->count + 1, sizeof(*words->items))) { free(copy); words->failed = true; return; }
    words->items[words->count++] = copy;
    words->items[words->count] = NULL;
}
static void option(struct words *words, const char *name, const char *value) { if (*value) { word(words, name); word(words, value); } }
static void words_free(struct words *words) {
    for (size_t i = 0; i < words->count; i++) free(words->items[i]);
    free(words->items);
}
/* The argv of a step, separated by commas. A plan passes one of the step's own
 * inputs to a command as @input/<name>. */
static void words_of_argv(struct words *words, const struct step *step, bool inputs) {
    char *argv = strdup(step->row.field[ROW_ARGV]), path[F_PATH];
    if (!argv) { words->failed = true; return; }
    for (char *at = argv, *next; *at; at = next) {
        size_t length = strcspn(at, ",");
        next = at + length + (at[length] != '\0');
        at[length] = '\0';
        if (!inputs || !*step->inputs || strncmp(at, "@input/", 7) || !at[7]) word(words, at);
        else if (f_path(path, sizeof(path), step->inputs, at + 7)) words->failed = true;
        else word(words, path);
    }
    free(argv);
}
static bool prompt_of(const struct step *step, const struct step_row *profile, char path[F_PATH]) {
    struct f_head head; char tree[F_PATH];
    if (*step->prompt) return !f_copy(path, F_PATH, step->prompt);
    if (*profile->field[3]) return !f_path(path, F_PATH, step->inputs, profile->field[3]);
    if (!f_head_of_branch(step->row.field[ROW_HEAD], &head)) return false;
    f_record_copy(head.directory, "worktree", tree, sizeof(tree));
    return *tree && !f_path(path, F_PATH, tree, profile->field[2]);
}
/* The agent run of another step, for this one to go on with. */
static bool conversation_of(const struct step *step, const char *other, char id[64]) {
    char record[F_PATH], number[32], path[F_PATH];
    if (f_format(record, sizeof(record), "%s/steps/%s", step->run.dir, other)) return false;
    f_record_copy(record, "authoritative-attempt", number, sizeof(number));
    return *number && strspn(number, "0123456789") == strlen(number) && !f_format(path, sizeof(path), "%s/attempt-%s/stdout", record, number) && agent_run_of(path, id);
}
static bool agent_words(struct words *words, const struct step *step, const struct step_row *profile) {
    char prompt[F_PATH], result[F_PATH], again[64];
    if (!prompt_of(step, profile, prompt)) return false;
    word(words, "exec"); word(words, "--exit-code"); word(words, "--json");
    option(words, "--branch", step->row.field[ROW_HEAD]); option(words, "--profile", step->row.field[ROW_PROFILE]); option(words, "--prompt-file", prompt);
    if (*profile->field[4]) { if (f_path(result, sizeof(result), step->outputs, profile->field[4])) return false; option(words, "--result-file", result); }
    option(words, "--require", profile->field[5]);
    if (*profile->field[6]) { if (!conversation_of(step, profile->field[6], again)) return false; option(words, "--resume-run", again); }
    /* The user approved the plan, and nobody can answer a headless agent. */
    if (step->plan) word(words, "--unattended");
    option(words, "--timeout", step->row.field[ROW_TIMEOUT]);
    return true;
}
static bool exec_words(struct words *words, const struct step *step) {
    struct step_row profile; bool known;
    /* What only the user may do is refused in here (f_by_user). Not set for
     * spawn: a tmux server started there would pass it on to the user's own
     * sessions. */
    if (*step->row.field[ROW_PROFILE] || step->plan) {
        char name[F_PATH]; const char *slash = strrchr(step->run.dir, '/');
        if (f_format(name, sizeof(name), "%s/%s", slash ? slash + 1 : step->run.dir, step->id) || setenv("HYDRA_WORKFLOW_STEP", name, 1) || unsetenv("HYDRA_PLAN_ALLOW_AGENT")) return false;
    }
    if (*step->row.field[ROW_PROFILE]) {
        known = step_row(&profile, step->run.dir, "graph.tsv", "profile_args", step->id) && agent_words(words, step, &profile);
        step_row_free(&profile);
        return known;
    }
    word(words, "exec"); word(words, "--exit-code");
    option(words, "--branch", step->row.field[ROW_HEAD]); option(words, "--timeout", step->row.field[ROW_TIMEOUT]);
    if (*step->row.field[ROW_ARGV]) { word(words, "--"); words_of_argv(words, step, step->plan); }
    else { word(words, "--shell"); word(words, step->row.field[ROW_COMMAND]); word(words, "--allow-shell"); }
    return true;
}
static bool spawn_words(struct words *words, const struct step *step) {
    struct step_row terminal; char base[80];
    /* A plan's heads start from the commit it was approved at, wherever the
     * checkout is by the time the step runs. */
    f_record_copy(step->run.dir, "base-commit", base, sizeof(base));
    if (step->plan && setenv("HYDRA_WORKFLOW_SPAWN_BASE", base, 1)) return false;
    word(words, "spawn"); word(words, step->row.field[ROW_BRANCH]);
    if (step_row(&terminal, step->run.dir, "graph.tsv", "terminal_mode", step->id) && !strcmp(terminal.field[2], "headless")) word(words, "--headless");
    step_row_free(&terminal);
    option(words, "--group", step->row.field[ROW_GROUP]);
    if (*step->row.field[ROW_PROFILE]) option(words, "--profile", step->row.field[ROW_PROFILE]); else word(words, "--no-agent");
    option(words, "--completion-policy", step->row.field[ROW_POLICY]);
    return true;
}
static bool wait_words(struct words *words, const struct step *step) {
    word(words, "wait"); word(words, step->row.field[ROW_HEAD]); option(words, "--timeout", step->row.field[ROW_TIMEOUT]);
    return true;
}
static bool message_words(struct words *words, const struct step *step) {
    word(words, "send"); word(words, step->row.field[ROW_HEAD]); word(words, step->row.field[ROW_MESSAGE]);
    return true;
}
static bool approve_words(struct words *words, const struct step *step) {
    word(words, "gate"); word(words, "approve"); word(words, step->row.field[ROW_HEAD]);
    word(words, "--name"); word(words, step->row.field[ROW_NAME]); word(words, "--by"); word(words, step->row.field[ROW_BY]);
    option(words, "--reason", step->row.field[ROW_REASON]);
    return true;
}
static bool kill_words(struct words *words, const struct step *step) {
    word(words, "kill"); word(words, step->row.field[ROW_HEAD]);
    if (!strcmp(step->row.field[ROW_FORCE], "true")) word(words, "--force");
    return true;
}
static bool gate_words(struct words *words, const struct step *step) {
    word(words, "gate"); word(words, "run"); word(words, step->row.field[ROW_HEAD]); word(words, "--name"); word(words, step->row.field[ROW_NAME]); word(words, "--");
    if (*step->row.field[ROW_ARGV]) { words_of_argv(words, step, false); return true; }
    word(words, "sh"); word(words, "-c"); word(words, step->row.field[ROW_COMMAND]);
    return !strcmp(step->row.field[ROW_ALLOW], "true");
}
static bool command_words(struct words *words, const struct step *step) {
    static const struct { const char *kind; bool (*add)(struct words *words, const struct step *step); } kinds[] = {
        {"spawn", spawn_words}, {"wait", wait_words}, {"message", message_words}, {"approve", approve_words}, {"kill", kill_words}, {"exec", exec_words}, {"gate", gate_words}};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++)
        if (!strcmp(step->row.field[ROW_KIND], kinds[i].kind)) return kinds[i].add(words, step) && !words->failed;
    return false;
}

/* --- processes --- */

static void as_the_caller(const struct step *step) {
    if (step->locale) (void)setenv("LC_ALL", step->locale, 1);
    else (void)unsetenv("LC_ALL");
    (void)signal(SIGPIPE, SIG_DFL); (void)signal(SIGTERM, SIG_DFL); (void)signal(SIGHUP, SIG_DFL);
}
static int exec_failed(const char *program) {
    int missing = errno == ENOENT;
    fprintf(stderr, "Error: cannot run %s: %s\n", program, strerror(errno));
    return missing ? 127 : 126;
}
int step_command(struct step *step) {
    struct words words = {0}; int status = 2;
    word(&words, f_hydra);
    if (command_words(&words, step)) {
        as_the_caller(step);
        execvp(words.items[0], words.items);
        status = exec_failed(words.items[0]);
    }
    words_free(&words);
    return status;
}
static int ended(pid_t pid) {
    int status;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
int step_hydra(const struct step *step, char *const argv[]) {
    pid_t pid;
    (void)fflush(NULL);
    if (!(pid = fork())) {
        as_the_caller(step);
        execvp(argv[0], argv);
        _exit(exec_failed(argv[0]));
    }
    return pid < 0 ? 1 : ended(pid);
}

static const int cancelling[] = {SIGHUP, SIGINT, SIGTERM};
#define CANCELLING (sizeof(cancelling) / sizeof(*cancelling))
static volatile sig_atomic_t cancelled, pending;
static void on_cancel(int signal_number) { (void)signal_number; cancelled = pending = 1; }
static void on_child(int signal_number) { (void)signal_number; }
static void on_stop(int signal_number) { f_stopped = signal_number; }
static void handle(int signal_number, void (*handler)(int), int flags) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = handler; action.sa_flags = flags;
    sigemptyset(&action.sa_mask);
    (void)sigaction(signal_number, &action, NULL);
}
/* A signal that is ignored, as under nohup, stays ignored. */
static bool ignored(int signal_number) {
    struct sigaction action;
    return !sigaction(signal_number, NULL, &action) && action.sa_handler == SIG_IGN;
}
void step_trap(void) {
    cancelled = pending = 0;
    /* What the worker reads from git meanwhile is read to its end. */
    for (size_t i = 0; i < CANCELLING; i++) if (!ignored(cancelling[i])) handle(cancelling[i], on_cancel, SA_RESTART);
}
static bool put_on(const char *path, int flags, int descriptor) {
    int fd = open(path, flags, 0600); bool done = fd >= 0 && dup2(fd, descriptor) >= 0;
    if (fd > STDERR_FILENO) (void)close(fd);
    return done;
}
/* Like a command that a shell runs in the background, it does not hear the
 * terminal's interrupt; the worker does, and stops it. */
static void child(struct step *step, step_job job, const char *out, const char *errors, const sigset_t *mask) {
    int status = 126;
    (void)signal(SIGINT, SIG_IGN); (void)signal(SIGQUIT, SIG_IGN); (void)signal(SIGCHLD, SIG_DFL); (void)signal(SIGPIPE, SIG_IGN);
    if (!ignored(SIGTERM)) handle(SIGTERM, on_stop, 0);
    if (!ignored(SIGHUP)) handle(SIGHUP, on_stop, 0);
    (void)sigprocmask(SIG_SETMASK, mask, NULL);
    if (put_on("/dev/null", O_RDONLY, STDIN_FILENO) && put_on(out, O_WRONLY | O_CREAT | O_TRUNC, STDOUT_FILENO) && put_on(errors, O_WRONLY | O_CREAT | O_TRUNC, STDERR_FILENO)) status = job(step);
    if (fflush(stdout) && !status) status = 1;
    _exit(status);
}
static void remember(const struct step *step, pid_t pid) {
    char started[WDR_START];
    wdr_process_start(pid, started);
    if (!f_record_put(step->record, "command-start", started) || !f_record_put_number(step->record, "command-pid", (int64_t)pid))
        fputs("Error: the command of the step could not be recorded\n", stderr);
}
/* Once the command has ended its PID may be another process's while the step
 * still commits and seals: a cancellation must not signal that one. */
static void forget(const struct step *step) {
    static const char *const names[] = {"command-pid", "command-start"}; char path[F_PATH];
    for (size_t i = 0; i < 2; i++) if (!f_path(path, sizeof(path), step->record, names[i])) (void)unlink(path);
}
static int wait_for(pid_t pid, const sigset_t *mask) {
    int status = 0; pid_t done;
    while (!(done = waitpid(pid, &status, WNOHANG))) {
        if (!pending) (void)sigsuspend(mask);
        if (pending) { pending = 0; wdr_signal_tree(pid, SIGTERM); }
    }
    return done < 0 ? 1 : WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
bool step_cancelled(void) { return cancelled; }
int step_run(struct step *step, step_job job, const char *out, const char *errors) {
    sigset_t held, before; pid_t pid = -1; int status = 1;
    (void)fflush(NULL);
    /* Held, so that none comes between a look and the wait for the next. */
    sigemptyset(&held); sigaddset(&held, SIGCHLD);
    for (size_t i = 0; i < CANCELLING; i++) sigaddset(&held, cancelling[i]);
    (void)sigprocmask(SIG_BLOCK, &held, &before);
    /* Only here: elsewhere the end of a child would break off a read of its
     * output, which macOS does when both come at once. */
    handle(SIGCHLD, on_child, 0);
    if (!cancelled && !(pid = fork())) child(step, job, out, errors, &before);
    if (!cancelled && pid > 0) { remember(step, pid); status = wait_for(pid, &before); }
    (void)sigprocmask(SIG_SETMASK, &before, NULL);
    for (size_t i = 0; i < CANCELLING; i++) if (!ignored(cancelling[i])) (void)signal(cancelling[i], SIG_DFL);
    (void)signal(SIGCHLD, SIG_DFL);
    forget(step);
    return cancelled ? 143 : status;
}
