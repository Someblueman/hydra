#include "fleet/pool/pool.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* A pool worker: takes a task, runs it with the public command, reports, and
 * goes on until nothing is left. That command asks for a place, watches the
 * work and recovers it; the worker only keeps its claim alive and passes a
 * cancellation on. */
#define POLL_MS 200

/* Asked to stop. Not f_stopped: the worker still needs its locks to report
 * what became of the task. */
static volatile sig_atomic_t stopping;
static void stop(int signal_number) { (void)signal_number; stopping = 1; }

struct job { struct pool *pool; const char *id, *token; int64_t lease; char directory[F_PATH], attempt[F_PATH]; };

/* The command of a task, to free with its first two texts. */
struct command { char **argv, *definition, *lines; };
static void command_free(struct command *command) { free(command->argv); free(command->definition); free(command->lines); }
static bool command_of(const struct job *job, struct command *command) {
    static const char *const workflow[] = {"workflow", "run", NULL}, *const execute[] = {"exec", "--exit-code", "--branch", NULL};
    bool runs = f_record_is(job->directory, "kind", "workflow"); char path[F_PATH]; size_t count = 8, at = 0;
    if (!runs && !f_record_is(job->directory, "kind", "exec")) return false;
    command->definition = f_record_text(job->directory, "definition");
    command->lines = f_path(path, sizeof(path), job->directory, "argv") ? NULL : f_read(path, 2U * 1024U * 1024U);
    if (!command->definition || !command->lines) return false;
    for (const char *c = command->lines; *c; c++) count += *c == '\n';
    if (!(command->argv = calloc(count, sizeof(*command->argv)))) return false;
    command->argv[at++] = (char *)f_hydra;
    for (const char *const *word = runs ? workflow : execute; *word; word++) command->argv[at++] = (char *)*word;
    command->argv[at++] = command->definition;
    if (runs) return true;
    command->argv[at++] = (char *)"--";
    for (char *line = command->lines; *line && at + 1 < count; ) {
        command->argv[at++] = line;
        line += strcspn(line, "\n");
        if (*line) *line++ = '\0';
    }
    return true;
}

static int output(const char *directory, const char *name) {
    char path[F_PATH];
    return f_path(path, sizeof(path), directory, name) ? -1 : open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
}
static void become_command(const struct job *job, char *const argv[], const int streams[2]) {
    signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL); signal(SIGHUP, SIG_DFL); signal(SIGPIPE, SIG_DFL);
    if (chdir(job->pool->repository) || dup2(streams[0], STDOUT_FILENO) < 0 || dup2(streams[1], STDERR_FILENO) < 0) _exit(126);
    execvp(argv[0], argv);
    _exit(127);
}
static pid_t start(const struct job *job) {
    struct command command = {0}; int streams[2] = {output(job->attempt, "stdout"), output(job->attempt, "stderr")}; pid_t child = -1;
    if (streams[0] >= 0 && streams[1] >= 0 && command_of(job, &command)) {
        (void)fflush(stdout);
        child = fork();
        if (!child) become_command(job, command.argv, streams);
    }
    for (int i = 0; i < 2; i++) if (streams[i] >= 0) close(streams[i]);
    command_free(&command);
    return child;
}

/* False when the task is no longer this worker's. A lock that cannot be had
 * now is tried again at the next turn. */
static bool renewed(const struct job *job) {
    struct pool *pool = job->pool; struct pool_task *task; bool ours = true;
    pool->quiet = true;
    if (pool_lock(pool)) {
        ours = pool_load(pool) && (task = pool_task(pool, job->id)) && pool_renew(pool, task, job->token, job->lease);
        pool_unlock(pool);
    }
    pool->quiet = false;
    return ours;
}
static bool must_stop(const struct job *job, long *renew_at) {
    long every = (long)(job->lease > 2 ? job->lease / 2 : 1) * 1000L;
    if (stopping || f_record_has(job->directory, "cancel-requested") || f_record_has(job->pool->directory, "cancel-requested")) return true;
    if (!*renew_at) *renew_at = f_milliseconds() + every;
    if (f_milliseconds() < *renew_at) return false;
    *renew_at = f_milliseconds() + every;
    return !renewed(job);
}
/* Waits for the command and gives its exit status. Only the command itself
 * is told to stop: it stops its work as hydra workflow cancel would. */
static int follow(const struct job *job, pid_t child) {
    int status = 0; long renew_at = 0; bool told = false; pid_t ended;
    while (!(ended = waitpid(child, &status, WNOHANG)) || (ended < 0 && errno == EINTR)) {
        if (!told && must_stop(job, &renew_at)) told = !kill(child, SIGTERM);
        f_pause(POLL_MS);
    }
    if (ended < 0) return 127;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
/* Runs the task; its output and exit status stay with the attempt. */
static bool execute(const struct job *job) {
    pid_t child = start(job); int code;
    if (child < 0) return false;
    if (!f_record_put_number(job->attempt, "command-pid", (int64_t)child)) fputs("Error: the attempt's process could not be saved\n", stderr);
    code = follow(job, child);
    return f_record_put_number(job->attempt, "exit-code", code) && !code;
}

struct report { const char *outcome, *state; char run[64]; };
static bool report(const struct job *job, bool good, struct report *report) {
    struct pool *pool = job->pool; struct pool_task *task;
    *report = (struct report){.outcome = good ? "succeeded" : "failed", .state = "stale-owner"};
    if (!pool_lock(pool)) return false;
    if (pool_load(pool) && (task = pool_task(pool, job->id))) {
        if (f_record_is(task->directory, "kind", "workflow")) pool_run_of(task, report->run);
        pool->quiet = true;
        if (pool_complete(pool, task, job->token, report->outcome, report->run)) report->state = pool_state_names[task->state];
        pool->quiet = false;
    }
    pool_unlock(pool);
    return true;
}
static void add_result(struct hydra_text *results, const char *id, const struct report *report) {
    hydra_text_format(results, "%s{\"task_id\":\"%s\",\"outcome\":\"%s\",\"state\":\"%s\",\"run_id\":", results->length ? "," : "", id, report->outcome, report->state);
    if (*report->run) f_add_json(results, report->run); else hydra_text_add(results, "null");
    hydra_text_add(results, "}");
}

/* One task. False when the worker cannot go on; *reason is set when it is
 * done. */
static bool work_on(struct pool *pool, struct pool_claim *claim, struct hydra_text *results, const char **reason) {
    struct job job = {.pool = pool, .token = claim->token, .lease = claim->lease}; struct report done; char id[POOL_NAME]; bool claimed, good;
    if (!pool_lock(pool)) return false;
    claimed = pool_load(pool) && pool_claim(pool, claim);
    pool_unlock(pool);
    if (!claimed) return false;
    if (!claim->task) { *reason = claim->reason; return true; }
    if (f_copy(id, sizeof(id), claim->task->id) || f_copy(job.directory, F_PATH, claim->task->directory) || !pool_attempt(claim->task, job.attempt)) return pool_failed(pool);
    job.id = id;
    if (!pool->json) printf("Task %s: claimed by %s\n", id, claim->worker);
    good = execute(&job);
    if (!report(&job, good, &done)) return false;
    if (!pool->json) printf("Task %s: %s (reported %s)\n", id, done.state, done.outcome);
    add_result(results, id, &done);
    return true;
}
static void show_work(const struct pool *pool, const char *worker, int64_t count, const char *reason, const char *results) {
    if (!pool->json) { printf("Worker %s executed %lld task(s); stopped: %s\n", worker, (long long)count, reason); return; }
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"pool run\",\"data\":{\"pool\":\"%s\",\"worker\":", pool->name);
    f_print_json(worker);
    printf(",\"executed\":%lld,\"stopped\":\"%s\",\"results\":[%s]}}\n", (long long)count, reason, results);
}
int pool_work(struct pool *pool, const char *worker, int64_t most, int64_t lease) {
    struct pool_claim claim = {.worker = worker, .owner = (int64_t)getpid(), .lease = lease}; struct hydra_text results = {0};
    const char *reason = NULL; char *list; int64_t count = 0; struct sigaction act = {.sa_handler = stop};
    (void)sigaction(SIGHUP, &act, NULL); (void)sigaction(SIGINT, &act, NULL); (void)sigaction(SIGTERM, &act, NULL);
    while (!reason) {
        if (stopping) { reason = "interrupted"; break; }
        if (!work_on(pool, &claim, &results, &reason)) { hydra_text_free(&results); return 1; }
        if (!reason && ++count == most) reason = "max_tasks";
    }
    if (!(list = hydra_text_take(&results))) return 1;
    show_work(pool, worker, count, reason, list);
    free(list);
    return strcmp(reason, "interrupted") ? 0 : 1;
}
