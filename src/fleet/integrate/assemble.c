#define _XOPEN_SOURCE 700
#include "fleet/integrate/integrate.h"
#include "fleet/state/project.h"
#include "fleet/state/stage.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include "fleet/workflow/workflow_drive.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FREE_BYTES (1024ULL * 1024ULL)
#define POLL_MS 20
#define STOP_MS 3000
#define INTERRUPTED 130

/* Values are saved as they come, so that a resume knows how far this got. One
 * that cannot be saved ends the assembly. */
struct assembly { const struct integration *of; struct candidates candidates; struct f_names gates; bool unsaved; };
static void put(struct assembly *run, const char *name, const char *value) { if (!f_record_put(run->of->report, name, value)) run->unsaved = true; }
static void put_number(struct assembly *run, const char *name, int64_t value) { if (!f_record_put_number(run->of->report, name, value)) run->unsaved = true; }
/* What to run next, after "hydra integrate". */
static bool failed(const struct assembly *run, const char *state, const char *class, const char *candidate, const char *gate, const char *action) {
    char next[200];
    if (f_format(next, sizeof(next), !strcmp(action, "cleanup") ? "hydra integrate cleanup %s --apply" : "hydra integrate resume %s", run->of->run)) *next = '\0';
    failure_record(run->of, state, class, candidate, gate, next);
    return false;
}

/* --- a child process --- */

/* It records its own ID before it starts the command, so that a resume can stop
 * the command even when Hydra dies right here. */
static void start(const struct assembly *run, char *const argv[], const char *directory, const char *out, const char *errors) {
    char path[F_PATH]; int to[2];
    if (f_path(path, sizeof(path), directory, out) || (to[0] = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0 || f_path(path, sizeof(path), directory, errors) || (to[1] = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0) _exit(126);
    if (!f_record_put_number(run->of->report, "active-child", (int64_t)getpid()) || chdir(run->of->worktree) || setenv("PWD", run->of->worktree, 1) || dup2(to[0], STDOUT_FILENO) < 0 || dup2(to[1], STDERR_FILENO) < 0) _exit(126);
    execvp(argv[0], argv);
    _exit(127);
}
static int ended(pid_t pid) {
    int status; long told = 0;
    for (;;) {
        pid_t got = waitpid(pid, &status, WNOHANG); long now = f_milliseconds();
        if (got == pid) return f_exit_code(status);
        if (got < 0 && errno != EINTR) return 126;
        if (f_stopped && !told) { told = now; wdr_signal_tree(pid, SIGTERM); }
        else if (told && now - told > STOP_MS) { told = now; wdr_signal_tree(pid, SIGKILL); }
        f_pause(POLL_MS);
    }
}
static int run_child(const struct assembly *run, char *const argv[], const char *directory, const char *out, const char *errors) {
    char path[F_PATH]; pid_t pid = fork(); int status;
    if (!pid) start(run, argv, directory, out, errors);
    status = pid < 0 ? 126 : ended(pid);
    if (!f_path(path, sizeof(path), run->of->report, "active-child")) (void)unlink(path);
    return status;
}

/* --- gates --- */

static bool gate_failed(const struct assembly *run, const char *candidate, size_t number, bool dirty) {
    char gate[32], next[F_PATH + 200];
    if (f_format(gate, sizeof(gate), "%zu", number)) return false;
    if (!dirty) return failed(run, "verification-failed", "gate", candidate, gate, "resume");
    if (f_format(next, sizeof(next), "remove gate-created changes from %s, then hydra integrate resume %s", run->of->worktree, run->of->run)) *next = '\0';
    failure_record(run->of, "verification-failed", "gate-mutation", candidate, gate, next);
    return false;
}
static bool run_gate(struct assembly *run, size_t index, const char *candidate, size_t number) {
    char name[80], directory[F_PATH]; char *command = run->gates.names[number - 1], *argv[] = {(char *)"sh", (char *)"-c", command, NULL}; int64_t attempt; int status; bool dirty;
    if (f_format(name, sizeof(name), "gate-%zu-%zu-attempts", index, number)) return false;
    attempt = f_record_number(run->of->report, name) + 1;
    put_number(run, name, attempt);
    if (f_format(directory, sizeof(directory), "%s/gate-%zu-%zu-attempt-%lld", run->of->report, index, number, (long long)attempt) || f_mkdirs(directory) ||
        !f_record_put(directory, "command", command) || !f_record_put_number(directory, "started-at", (int64_t)time(NULL))) { run->unsaved = true; return false; }
    status = run_child(run, argv, directory, "stdout", "stderr");
    if (!f_record_put_number(directory, "exit-status", status) || !f_record_put_number(directory, "completed-at", (int64_t)time(NULL))) run->unsaved = true;
    if (f_stopped) return false;
    dirty = tree_dirty(run->of->worktree);
    return (!dirty && !status) || gate_failed(run, candidate, number, dirty);
}
static bool run_gates(struct assembly *run, size_t index, const char *candidate) {
    bool good = true;
    put(run, "progress-stage", "gates");
    for (size_t i = 0; good && i < run->gates.count; i++) good = !run->unsaved && run_gate(run, index, candidate, i + 1);
    return good;
}

/* --- merges --- */

static bool conflicted(const struct assembly *run, const struct candidate *candidate) {
    char path[F_PATH];
    if (!f_path(path, sizeof(path), run->of->report, "observed-conflicts")) (void)git_save(run->of->worktree, path, -1, (const char *const[]){"diff", "--name-only", "--diff-filter=U", NULL});
    (void)git_run(run->of->worktree, -1, (const char *const[]){"merge", "--abort", NULL});
    (void)failed(run, "observed-conflict", "conflict", candidate->branch, "", "cleanup");
    return f_say_no(&run->of->by, "conflict", "see hydra integrate status", "observed conflict at candidate %s; preserved report and worktree: %s", candidate->branch, run->of->run);
}
static bool room(const struct assembly *run) {
    struct statvfs disk;
    return !statvfs(run->of->worktree, &disk) && (unsigned long long)disk.f_bavail * disk.f_frsize >= FREE_BYTES;
}
static bool may_merge(const struct assembly *run, const struct candidate *candidate) {
    if (!candidate_current(&run->of->by, candidate)) return failed(run, "stale-candidate", "stale-candidate", candidate->branch, "", "cleanup");
    if (!target_unmoved(run->of)) return failed(run, "stale-target", "stale-target", candidate->branch, "", "cleanup");
    return room(run) || failed(run, "resource-refused", "disk", candidate->branch, "", "resume");
}
static bool merge_one(struct assembly *run, size_t index) {
    const struct candidate *candidate = &run->candidates.rows[index - 1]; char out[40], errors[40], now[COMMIT];
    char *argv[] = {(char *)"git", (char *)"merge", (char *)"--no-ff", (char *)"--no-edit", candidate->commit, NULL}; int status;
    put(run, "current-candidate", candidate->branch); put(run, "progress-stage", "merge");
    if (run->unsaved || !may_merge(run, candidate) || f_format(out, sizeof(out), "merge-%zu.stdout", index) || f_format(errors, sizeof(errors), "merge-%zu.stderr", index)) return false;
    status = run_child(run, argv, run->of->report, out, errors);
    if (f_stopped) return false;
    if (status) return conflicted(run, candidate);
    if (!commit_of(run->of->worktree, "HEAD", now)) { run->unsaved = true; return false; }
    /* In this order a resume after a crash in between merges or checks again,
     * and never leaves a check out. */
    put(run, "last-result-commit", now);
    if (run->of->train) put(run, "progress-stage", "gates");
    put_number(run, "completed-candidates", (int64_t)index);
    return !run->unsaved;
}
static bool verified(struct assembly *run) {
    char now[COMMIT], next[200];
    if (!target_unmoved(run->of)) return failed(run, "stale-target", "stale-target", "final", "", "cleanup");
    if (!commit_of(run->of->worktree, "HEAD", now) || f_format(next, sizeof(next), "hydra integrate cleanup %s --apply", run->of->run)) { run->unsaved = true; return false; }
    put(run, "result-commit", now); put_number(run, "verified-at", (int64_t)time(NULL)); put(run, "recovery-action", next); put_number(run, "completed-at", (int64_t)time(NULL));
    if (!run->unsaved) put(run, "state", "verified");
    return !run->unsaved;
}
static bool assemble(struct assembly *run) {
    size_t done = (size_t)f_record_number(run->of->report, "completed-candidates"); bool train = run->of->train, good = true;
    if (train && done && done <= run->candidates.count && f_record_is(run->of->report, "progress-stage", "gates")) good = run_gates(run, done, run->candidates.rows[done - 1].branch);
    for (size_t index = done + 1; good && !f_stopped && index <= run->candidates.count; index++) good = merge_one(run, index) && (!train || run_gates(run, index, run->candidates.rows[index - 1].branch));
    if (good && !f_stopped && !train) good = run_gates(run, 0, "all-candidates");
    return good && !f_stopped && verified(run);
}

/* --- being stopped --- */

static void stop(int number) { f_stopped = number; }
static void listen(bool on) {
    static const int signals[] = {SIGHUP, SIGINT, SIGTERM}; struct sigaction action = {0}, before;
    /* Git answers that are being read go on; the next step looks at f_stopped. */
    action.sa_handler = on ? stop : SIG_DFL; action.sa_flags = SA_RESTART;
    (void)sigemptyset(&action.sa_mask);
    for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); i++) {
        /* One that is ignored, as nohup does, stays so. */
        if (!sigaction(signals[i], NULL, &before) && before.sa_handler != SIG_IGN) (void)sigaction(signals[i], &action, NULL);
    }
}
static void interrupted(const struct assembly *run) {
    char candidate[256];
    if (merge_unfinished(run->of->worktree)) (void)git_run(run->of->worktree, -1, (const char *const[]){"merge", "--abort", NULL});
    f_record_copy(run->of->report, "current-candidate", candidate, sizeof(candidate));
    (void)failed(run, f_record_file(run->of->report, "cancel-requested") ? "cancelled" : "interrupted", "interruption", candidate, "", "resume");
}
static bool load_gates(struct f_names *gates, const char *report) {
    char path[F_PATH], *text = f_path(path, sizeof(path), report, "gates.argv") ? NULL : f_read(path, F_LIMIT), *save = NULL; bool good = text != NULL;
    for (char *line = good ? strtok_r(text, "\n", &save) : NULL; good && line; line = strtok_r(NULL, "\n", &save)) good = names_add(gates, line);
    free(text);
    return good;
}
static int finish(struct assembly *run, bool good) {
    if (f_stopped && !good) { interrupted(run); return INTERRUPTED; }
    if (good) return 0;
    if (run->unsaved) (void)f_say_failed(&run->of->by);
    return 1;
}
int assembly_go_on(const struct integration *integration) {
    struct assembly run = {.of = integration}; int status;
    listen(true);
    if (!candidates_load(&run.candidates, integration->report) || !load_gates(&run.gates, integration->report)) run.unsaved = true;
    status = finish(&run, !run.unsaved && assemble(&run));
    listen(false);
    candidates_free(&run.candidates); f_names_free(&run.gates);
    return status;
}

/* --- a new one --- */

static void put_lists(struct f_stage *stage, const struct request *request, const struct bound *bound, const struct candidates *found) {
    struct hydra_text manifest = {0}, gates = {0}; char *texts[3];
    hydra_text_format(&manifest, "schema_version\t1\nmode\t%s\nselector\t%s\nbase_commit\t%s\ntarget_ref\t%s\ninitial_target_commit\t%s\n", request->train ? "train" : "integration", request->selector, bound->base, bound->target_ref, bound->target);
    for (size_t i = 0; i < found->count; i++) hydra_text_format(&manifest, "candidate\t%zu\t%s\t%s\t%s\n", i + 1, found->rows[i].branch, found->rows[i].commit, found->rows[i].base);
    for (size_t i = 0; i < request->gates.count; i++) { hydra_text_format(&manifest, "gate\t%zu\t%s\n", i + 1, request->gates.names[i]); hydra_text_format(&gates, "%s\n", request->gates.names[i]); }
    texts[0] = hydra_text_take(&manifest); texts[1] = candidates_text(found); texts[2] = hydra_text_take(&gates);
    for (size_t i = 0; i < 3; i++) {
        static const char *const files[] = {"manifest.tsv", "candidates.tsv", "gates.argv"}, *const hashes[] = {"manifest-hash", "candidates-hash", "gates-hash"}; char digest[72];
        if (!texts[i]) { stage->failed = true; continue; }
        f_stage_put_text(stage, files[i], texts[i], "");
        if (stage->failed || !f_record_digest(stage->path, files[i], digest)) stage->failed = true; else f_stage_put(stage, hashes[i], digest);
        free(texts[i]);
    }
}
static bool report_make(struct integration *integration, const struct request *request, const struct bound *bound, const struct candidates *found) {
    char root[F_PATH], leaf[80], pid[32]; struct f_stage stage;
    if (f_path(root, sizeof(root), integration->by.records, "integrations") || f_mkdirs(root) || !f_id_new("run_", request->selector, integration->run) || f_path(integration->report, F_PATH, root, integration->run) || f_format(leaf, sizeof(leaf), "integration-%s", integration->run) ||
        !f_project_tree(integration->by.project, leaf, integration->worktree) || f_format(pid, sizeof(pid), "%ld", (long)getpid())) return false;
    stage = f_stage_open(root, "run");
    {
        const char *const values[][2] = {{"run-id", integration->run}, {"mode", request->train ? "train" : "integration"}, {"selector", request->selector}, {"base-ref", request->base}, {"base-commit", bound->base}, {"target-ref", bound->target_ref},
            {"target-commit", bound->target}, {"worktree", integration->worktree}, {"owner-pid", pid}, {"completed-candidates", "0"}, {"progress-stage", "merge"}, {"last-result-commit", bound->base}, {"state", "assembling"}};
        for (size_t i = 0; i < sizeof(values) / sizeof(*values); i++) f_stage_put(&stage, values[i][0], values[i][1]);
    }
    f_stage_put_time(&stage, "created-at", time(NULL));
    put_lists(&stage, request, bound, found);
    return f_stage_publish(&stage, integration->report);
}
static bool tree_add(const struct integration *integration, const char *base) {
    char out[F_PATH], errors[F_PATH]; int to, status;
    if (f_path(out, sizeof(out), integration->report, "worktree.stdout") || f_path(errors, sizeof(errors), integration->report, "worktree.stderr") || (to = open(errors, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0) return false;
    status = git_save(NULL, out, to, (const char *const[]){"worktree", "add", "--detach", integration->worktree, base, NULL});
    return !close(to) && !status;
}
static int execute_held(const struct f_caller *by, const struct request *request) {
    struct integration made = {.by = *by, .train = request->train}; struct bound bound; struct candidates found; char next[200]; bool good;
    if (!bound_find(&bound, by, request)) return 1;
    if (strcmp(bound.base, bound.target)) return f_say_no(by, "stale_base", "pass the commit that the target is at now with --base", "recorded base must equal the current target commit") ? 0 : 1;
    good = candidates_select(&found, by, request->selector) && (report_make(&made, request, &bound, &found) || f_say_failed(by));
    candidates_free(&found);
    if (!good) return 1;
    puts(made.run); (void)fflush(stdout);
    if (!integration_open(&made, by, made.run)) return 1;
    if (tree_add(&made, bound.base)) return assembly_go_on(&made);
    if (f_format(next, sizeof(next), "hydra integrate cleanup %s --apply", made.run)) *next = '\0';
    failure_record(&made, "assembly-failed", "worktree", "", "", next);
    return f_say_no(by, "git_failed", next, "git could not make the worktree; see worktree.stderr in %s", made.report) ? 0 : 1;
}
int integrate_execute(const struct f_caller *by, const struct request *request) {
    int status;
    if (!integration_lock(by, "verified integration assembly")) return 1;
    status = execute_held(by, request);
    integration_unlock(by);
    return status;
}
