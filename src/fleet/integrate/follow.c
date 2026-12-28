#define _XOPEN_SOURCE 700
#include "fleet/integrate/integrate.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include "fleet/workflow/workflow_drive.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define WAITS 50
#define WAIT_MS 100

/* --- an integration by its report --- */

bool integration_open(struct integration *integration, const struct f_caller *by, const char *run) {
    char mode[32];
    if (integration->run != run && f_copy(integration->run, sizeof(integration->run), run)) return f_say_failed(by);
    integration->by = *by;
    if (f_format(integration->report, F_PATH, "%s/integrations/%s", by->records, integration->run) || f_present(integration->report) != F_FOUND)
        return f_say_no(by, "run_not_found", "see the ID that hydra integrate printed", "integration report not found");
    f_record_copy(integration->report, "worktree", integration->worktree, F_PATH);
    f_record_copy(integration->report, "target-ref", integration->target_ref, sizeof(integration->target_ref));
    f_record_copy(integration->report, "target-commit", integration->target, COMMIT);
    f_record_copy(integration->report, "mode", mode, sizeof(mode));
    integration->train = !strcmp(mode, "train");
    return true;
}
static bool lock_named(const struct f_caller *by, char lock[160]) { return !f_format(lock, 160, "integration_target_%s", by->project); }
bool integration_lock(const struct f_caller *by, const char *operation) {
    char lock[160];
    return (lock_named(by, lock) && f_lock(lock, operation)) || f_say_no(by, "busy", "try again once it has finished", "another landing or integration is running in this project");
}
void integration_unlock(const struct f_caller *by) {
    char lock[160];
    if (lock_named(by, lock)) f_unlock(lock);
}
bool target_unmoved(const struct integration *integration) {
    char now[COMMIT];
    return *integration->target_ref && commit_of(NULL, integration->target_ref, now) && !strcmp(now, integration->target);
}
bool lists_unchanged(const struct integration *integration) {
    static const char *const lists[][2] = {{"manifest.tsv", "manifest-hash"}, {"candidates.tsv", "candidates-hash"}, {"gates.argv", "gates-hash"}}; char digest[72]; bool same = true;
    for (size_t i = 0; same && i < sizeof(lists) / sizeof(*lists); i++) same = f_record_digest(integration->report, lists[i][0], digest) && f_record_is(integration->report, lists[i][1], digest);
    return same;
}
/* Whether the worktree is at the commit that the report names, unchanged. */
static bool tree_at(const struct integration *integration, const char *name) {
    char now[COMMIT];
    return *integration->worktree && commit_of(integration->worktree, "HEAD", now) && f_record_is(integration->report, name, now) && !tree_dirty(integration->worktree);
}
void failure_record(const struct integration *integration, const char *state, const char *class, const char *candidate, const char *gate, const char *next) {
    char observed[COMMIT]; bool saved;
    if (!commit_of(NULL, integration->target_ref, observed) && f_copy(observed, sizeof(observed), "unavailable")) return;
    /* A resume can fail otherwise than the run before. */
    saved = f_record_put(integration->report, "failure-class", class) && f_record_put(integration->report, "failed-candidate", candidate) && f_record_put(integration->report, "failed-gate", gate) &&
        f_record_put(integration->report, "expected-target", integration->target) && f_record_put(integration->report, "observed-target", observed) && f_record_put(integration->report, "recovery-action", next) &&
        f_record_put_number(integration->report, "completed-at", (int64_t)time(NULL));
    /* The state last: who waits for it reads the others then. */
    if (!f_record_put(integration->report, "state", state) || !saved) (void)f_say_failed(&integration->by);
}

/* --- status --- */

static void print_value(const struct integration *integration, const char *label, const char *name) {
    char *value = f_record_text(integration->report, name);
    if (value && *value) printf("  %s: %s\n", label, value);
    free(value);
}
static void print_conflicts(const struct integration *integration) {
    char path[F_PATH], *text = f_path(path, sizeof(path), integration->report, "observed-conflicts") ? NULL : f_read(path, F_LIMIT), *save = NULL;
    for (char *line = text ? strtok_r(text, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) printf("  observed conflict: %s\n", line);
    free(text);
}
static int status(const struct integration *integration) {
    char state[64], next[F_PATH + 200];
    f_record_copy(integration->report, "state", state, sizeof(state));
    printf("Integration %s: %s\n  target: %s at %s\n  worktree: %s\n", integration->run, state, integration->target_ref, integration->target, integration->worktree);
    print_conflicts(integration);
    if (strcmp(state, "verified") && strcmp(state, "promoted")) {
        print_value(integration, "failure class", "failure-class"); print_value(integration, "failed candidate", "failed-candidate"); print_value(integration, "failed gate", "failed-gate");
        print_value(integration, "expected target", "expected-target"); print_value(integration, "observed target", "observed-target");
    }
    f_record_copy(integration->report, "recovery-action", next, sizeof(next));
    printf("  report: %s\n  recovery action: %s\n", integration->report, next);
    return 0;
}

/* --- cancel and resume --- */

/* The process whose ID the report has, while it runs; else 0. */
static pid_t alive(const struct integration *integration, const char *name) {
    char text[32];
    f_record_copy(integration->report, name, text, sizeof(text));
    return *text && !f_process_ended(text) ? (pid_t)strtol(text, NULL, 10) : 0;
}
static int cancel(const struct integration *integration) {
    pid_t owner; char state[64];
    if (!f_record_is(integration->report, "state", "assembling")) return f_say_no(&integration->by, "not_running", "see hydra integrate status", "integration %s is not running", integration->run) ? 0 : 1;
    if (!f_record_put_number(integration->report, "cancel-requested", (int64_t)time(NULL))) return f_say_failed(&integration->by) ? 0 : 1;
    if ((owner = alive(integration, "owner-pid")) > 1) (void)kill(owner, SIGTERM);
    for (int i = 0; i < WAITS && f_record_is(integration->report, "state", "assembling"); i++) f_pause(WAIT_MS);
    f_record_copy(integration->report, "state", state, sizeof(state));
    printf("Integration %s: %s\n", integration->run, state);
    return strcmp(state, "cancelled") ? 1 : 0;
}
static bool gone(const struct integration *integration, int number) {
    pid_t child = alive(integration, "active-child");
    if (child > 1) wdr_signal_tree(child, number);
    for (int i = 0; i < WAITS && alive(integration, "active-child"); i++) f_pause(WAIT_MS);
    return !alive(integration, "active-child");
}
/* The process that did it died: what it had started still runs. */
static bool abandoned(const struct integration *integration) {
    char path[F_PATH], candidate[256], next[200];
    if (alive(integration, "owner-pid")) return f_say_no(&integration->by, "running", "wait for it, or cancel it with hydra integrate cancel", "integration owner is still active");
    if (!gone(integration, SIGTERM) && !gone(integration, SIGKILL)) return f_say_no(&integration->by, "running", "stop the process that active-child in the report names", "residual integration child is still active");
    if (!f_path(path, sizeof(path), integration->report, "active-child")) (void)unlink(path);
    if (merge_unfinished(integration->worktree)) (void)git_run(integration->worktree, -1, (const char *const[]){"merge", "--abort", NULL});
    f_record_copy(integration->report, "current-candidate", candidate, sizeof(candidate));
    if (f_format(next, sizeof(next), "hydra integrate resume %s", integration->run)) return false;
    failure_record(integration, "interrupted", "interruption", candidate, "", next);
    return true;
}
static bool resumable(const struct integration *integration) {
    static const char *const states[] = {"interrupted", "cancelled", "verification-failed", "resource-refused"}; char state[64];
    f_record_copy(integration->report, "state", state, sizeof(state));
    for (size_t i = 0; i < sizeof(states) / sizeof(*states); i++) if (!strcmp(state, states[i])) return true;
    return f_say_no(&integration->by, "not_resumable", "see hydra integrate status", "integration state '%s' is not resumable", state);
}
static int resume_held(const struct integration *integration) {
    const struct f_caller *by = &integration->by; char path[F_PATH];
    /* Another resume can have been first. */
    if (!resumable(integration)) return 1;
    if (!target_unmoved(integration) || !tree_at(integration, "last-result-commit")) return f_say_no(by, "stale", "see hydra integrate status, then clean up and start again", "integration target or worktree binding is stale; target unchanged") ? 0 : 1;
    if (!lists_unchanged(integration)) return f_say_no(by, "stale", "clean it up and start again", "integration manifest changed; target unchanged") ? 0 : 1;
    if (!f_path(path, sizeof(path), integration->report, "cancel-requested")) (void)unlink(path);
    if (!f_record_put_number(integration->report, "owner-pid", (int64_t)getpid()) || !f_record_put(integration->report, "state", "assembling")) return f_say_failed(by) ? 0 : 1;
    return assembly_go_on(integration);
}
static int resume(const struct integration *integration) {
    int ended;
    if ((f_record_is(integration->report, "state", "assembling") && !abandoned(integration)) || !resumable(integration) || !integration_lock(&integration->by, "verified integration resume")) return 1;
    ended = resume_held(integration);
    integration_unlock(&integration->by);
    return ended;
}

/* --- approve and promote --- */

static int approve(const struct integration *integration, const char *actor) {
    char result[COMMIT];
    if (!f_record_is(integration->report, "state", "verified")) return f_say_no(&integration->by, "precondition_failed", "see hydra integrate status", "only a current passing verification can be approved") ? 0 : 1;
    if (!*actor || strpbrk(actor, "\t\r\n")) return f_say_no(&integration->by, "invalid_input", "pass --by <actor>", "an approval says who gives it") ? 0 : 1;
    f_record_copy(integration->report, "result-commit", result, sizeof(result));
    return (f_record_put_number(integration->report, "approved-at", (int64_t)time(NULL)) && f_record_put(integration->report, "approved-by", actor) && f_record_put(integration->report, "approved-result", result)) || f_say_failed(&integration->by) ? 0 : 1;
}
/* The worktree that has the target branch checked out; "" when none has. */
static bool target_tree(const char *ref, char tree[F_PATH]) {
    struct git git; char *line = NULL, *at = NULL; size_t size = 0; bool found = false;
    *tree = '\0';
    if (!git_open(&git, NULL, 2, (const char *const[]){"worktree", "list", "--porcelain", NULL})) return false;
    while (getline(&line, &size, git.out) > 0) {
        line[strcspn(line, "\n")] = '\0';
        if (!found && !strncmp(line, "worktree ", 9)) { free(at); at = strdup(line + 9); }
        found = found || (!strncmp(line, "branch ", 7) && !strcmp(line + 7, ref));
    }
    if (found && (!at || f_copy(tree, F_PATH, at))) *tree = '\0';
    free(line); free(at);
    return !git_close(&git) && (!found || *tree);
}
static bool candidates_current(const struct integration *integration) {
    struct candidates found; bool current = candidates_load(&found, integration->report);
    for (size_t i = 0; current && i < found.count; i++) current = candidate_current(&integration->by, &found.rows[i]);
    candidates_free(&found);
    return current;
}
static bool target_move(const struct integration *integration, const char *result) {
    const struct f_caller *by = &integration->by; char tree[F_PATH], label[400], now[COMMIT];
    if (!target_tree(integration->target_ref, tree)) return f_say_no(by, "git_failed", "run git worktree list", "the worktrees of the repository cannot be read; target unchanged");
    if (!*tree) return !git_run(NULL, 2, (const char *const[]){"update-ref", integration->target_ref, result, integration->target, NULL}) || f_say_no(by, "stale", "clean it up and start again", "concurrent target movement; target unchanged");
    if (f_format(label, sizeof(label), "target branch '%s'", integration->target_ref)) return false;
    return (tree_clean(by, tree, label) && commit_of(tree, "HEAD", now) && !strcmp(now, integration->target) && !git_run(tree, -1, (const char *const[]){"merge", "--ff-only", result, NULL})) ||
        f_say_no(by, "stale", "commit or stash what is in the way there, then promote again", "concurrent target movement or dirty target; target unchanged");
}
static bool promote_held(const struct integration *integration) {
    const struct f_caller *by = &integration->by; char result[COMMIT];
    f_record_copy(integration->report, "result-commit", result, sizeof(result));
    if (!*result || !f_record_is(integration->report, "state", "verified") || !f_record_is(integration->report, "approved-result", result) || !lists_unchanged(integration) || !target_unmoved(integration) || !tree_at(integration, "result-commit"))
        return f_say_no(by, "stale", "see hydra integrate status; a verified result is approved with hydra integrate approve", "approval, verification, or target binding is stale; target unchanged");
    if (!candidates_current(integration)) return f_say_no(by, "stale", "clean it up and start again", "candidate binding is stale; target unchanged");
    if (!target_move(integration, result)) return false;
    return (f_record_put_number(integration->report, "promoted-at", (int64_t)time(NULL)) && f_record_put(integration->report, "state", "promoted")) || f_say_failed(by);
}
static int promote(const struct integration *integration) {
    bool done;
    if (!integration_lock(&integration->by, "verified integration promotion")) return 1;
    done = promote_held(integration);
    integration_unlock(&integration->by);
    return done ? 0 : 1;
}

/* --- cleanup --- */

static int cleanup(const struct integration *integration) {
    const struct f_caller *by = &integration->by; struct stat info; const char *how = "removed";
    if (!f_record_has(integration->report, "state")) return f_say_no(by, "unrecorded", "look at the report", "refusing cleanup with unrecorded integration state") ? 0 : 1;
    if (!*integration->worktree || stat(integration->worktree, &info)) how = "already-absent";
    else if (!tree_clean(by, integration->worktree, "integration")) { fprintf(stderr, "Remaining: %s and %s\n", integration->worktree, integration->report); return 1; }
    else if (git_run(NULL, 2, (const char *const[]){"worktree", "remove", integration->worktree, NULL})) return 1;
    return (f_record_put(integration->report, "cleanup", how) && f_record_put_number(integration->report, "cleaned-at", (int64_t)time(NULL))) || f_say_failed(by) ? 0 : 1;
}

int integrate_follow(const struct f_caller *by, int argc, char **argv) {
    static const struct { const char *name; int (*run)(const struct integration *integration); } plain[] = {{"status", status}, {"report", status}, {"cancel", cancel}, {"resume", resume}, {"promote", promote}, {"cleanup", status}};
    struct integration integration;
    if (!f_valid_id(argv[1], "run_")) return f_say_no(by, "invalid_input", "see the ID that hydra integrate printed", "invalid integration run ID") ? 0 : 1;
    if (!integration_open(&integration, by, argv[1])) return 1;
    if (argc == 4 && !strcmp(argv[0], "approve") && !strcmp(argv[2], "--by")) return approve(&integration, argv[3]);
    if (argc == 3 && !strcmp(argv[0], "cleanup") && !strcmp(argv[2], "--apply")) return cleanup(&integration);
    for (size_t i = 0; argc == 2 && i < sizeof(plain) / sizeof(*plain); i++) if (!strcmp(argv[0], plain[i].name)) return plain[i].run(&integration);
    return f_say_no(by, "invalid_input", "run hydra integrate --help", "unknown or missing arguments for %s", argv[0]) ? 0 : 1;
}
