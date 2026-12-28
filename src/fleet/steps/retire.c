#define _XOPEN_SOURCE 700
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* A verifier head is one that a spawn step of the run made and on which only
 * steps of the role verify ran. Once the run is over each whose evidence is
 * sealed in the run's record is removed with hydra kill --protect-untracked,
 * which keeps the branch, as any kill does. One with changes that are in no
 * commit stays for the user to review. The heads of other roles stay until the
 * user lands or dismisses their result. What became of each is recorded under
 * retirement/<spawn step> and as an event of the run; a failure is told there
 * and never changes the run's result. */

/* --- what removing a worktree would lose --- */

static bool half_done(const char *tree) {
    static const char *const args[] = {"rev-parse", "--absolute-git-dir", NULL}, *const states[] = {"rebase-merge", "rebase-apply", "MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD"};
    char *directory = git_answer(tree, args); bool found = false;
    for (size_t i = 0; directory && !found && i < sizeof(states) / sizeof(*states); i++) found = f_record_has(directory, states[i]);
    free(directory);
    return found;
}
static bool prints(const char *tree, const char *const args[]) {
    char *line = git_answer(tree, args); bool said = line && *line;
    free(line);
    return said;
}
/* Changes, a rebase or merge in progress, commits of a detached HEAD that no
 * ref reaches, and commits or changes in a submodule, whose repository goes
 * with the worktree. */
static bool work_left(const char *tree) {
    static const char *const status[] = {"status", "--porcelain", NULL}, *const branch[] = {"symbolic-ref", "-q", "HEAD", NULL},
        *const loose[] = {"rev-list", "--max-count=1", "HEAD", "--not", "--branches", "--tags", "--remotes", NULL},
        *const inside[] = {"submodule", "--quiet", "foreach", "--recursive",
            "git rev-list --max-count=1 HEAD --branches --not --remotes 2>/dev/null; git status --porcelain --untracked-files=no 2>/dev/null; :", NULL};
    return prints(tree, status) || half_done(tree) || (git_run(tree, -1, branch) && prints(tree, loose)) || prints(tree, inside);
}

/* --- one head --- */

struct head { struct wdr_run *run; const char *step, *branch; char directory[F_PATH]; };
static void HYDRA_PRINTF(4, 5) note(const struct head *head, const char *state, const char *event, const char *format, ...) {
    struct hydra_text text = {0}; char *detail; va_list values;
    va_start(values, format); hydra_text_values(&text, format, values); va_end(values);
    detail = hydra_text_take(&text);
    if (detail && f_record_put(head->directory, "detail", detail) && f_record_put(head->directory, "state", state)) (void)wdr_event(head->run, head->step, event, detail);
    free(detail);
}
static int ended(pid_t pid) {
    int status;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
static bool kill_head(const struct head *head) {
    char log[F_PATH], *argv[] = {(char *)f_hydra, (char *)"kill", (char *)head->branch, (char *)"--protect-untracked", NULL}; pid_t pid;
    if (f_path(log, sizeof(log), head->directory, "kill.log")) return false;
    if (!(pid = fork())) {
        int in = open("/dev/null", O_RDONLY), out = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (in < 0 || out < 0 || dup2(in, STDIN_FILENO) < 0 || dup2(out, STDOUT_FILENO) < 0 || dup2(out, STDERR_FILENO) < 0 || setenv("HYDRA_NONINTERACTIVE", "1", 1)) _exit(127);
        execvp(argv[0], argv);
        _exit(127);
    }
    return pid > 0 && !ended(pid);
}
/* No step on the branch is active, and each that succeeded has its outputs in
 * the run's record. */
static bool sealed(struct wdr_run *run, const char *branch) {
    bool data = wdr_run_has(run, "data.json");
    for (size_t i = 0; i < run->count; i++) {
        const struct wdr_step *step = &run->steps[i]; struct step_row row; bool on; char attempt[64], seal[128], line[8];
        on = strcmp(step->kind, "spawn") && strcmp(step->kind, "approval-wait") && step_row(&row, run->dir, "graph.tsv", "step", step->id);
        if (on) { on = !strcmp(row.field[ROW_HEAD], branch); step_row_free(&row); }
        if (!on || f_listed((const char *const[]){"failed", "cancelled", "queued", NULL}, step->state)) continue;
        if (strcmp(step->state, "succeeded")) return false;
        if (!data) continue;
        wdr_step_line(run, i, "attempts", attempt, sizeof(attempt));
        if (f_format(seal, sizeof(seal), "attempt-%s/data-seal.json", attempt)) return false;
        wdr_step_line(run, i, seal, line, sizeof(line));
        if (!*line) return false;
    }
    return true;
}
static void retire(struct head *head) {
    struct f_head found; char tree[F_PATH]; const char *branch = head->branch;
    if (f_format(head->directory, sizeof(head->directory), "%s/retirement/%s", head->run->dir, head->step) || f_record_has(head->directory, "state") || f_mkdirs(head->directory)) return;
    if (!sealed(head->run, branch)) { note(head, "kept", "head.retire_skipped", "verifier head %s kept: its evidence is not sealed in the run record", branch); return; }
    if (!f_head_of_branch(branch, &found) || f_record_is(found.directory, "desired-state", "stopped")) { note(head, "retired", "head.retired", "verifier head %s was already removed", branch); return; }
    f_record_copy(found.directory, "worktree", tree, sizeof(tree));
    if (*tree && wdr_is_dir(tree) && work_left(tree)) {
        note(head, "kept", "head.retire_skipped", "verifier head %s kept: it has uncommitted or untracked changes; review them, then remove it with hydra kill %s", branch, branch);
        return;
    }
    if (kill_head(head)) note(head, "retired", "head.retired", "verifier head %s retired after the run; its evidence stays in the run record and branch %s is kept", branch, branch);
    else note(head, "failed", "head.retire_failed", "could not retire verifier head %s; see retirement/%s/kill.log in the run record, or remove it with hydra kill %s", branch, head->step, branch);
}

/* --- all of them --- */

/* plan-roles.tsv: step, role, kind, head. Whether only verifying steps ran on
 * the branch, and at least one. */
static bool only_verified(const char *roles, const char *branch) {
    bool verifies = false, works = false; char *copy = strdup(roles), *rest = NULL;
    for (char *line = copy ? strtok_r(copy, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) {
        char *more = NULL, *step = strtok_r(line, "\t", &more), *role = strtok_r(NULL, "\t", &more), *kind = strtok_r(NULL, "\t", &more), *on = strtok_r(NULL, "\t", &more);
        if (!step || !on || !strcmp(kind, "spawn") || strcmp(on, branch)) continue;
        if (!strcmp(role, "verify")) verifies = true; else works = true;
    }
    free(copy);
    return verifies && !works;
}
static bool over(const struct wdr_run *run) {
    char state[32];
    wdr_run_line(run, "state", state, sizeof(state));
    return !strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled");
}
int run_retire(const char *directory) {
    struct wdr_run run; char path[F_PATH], *roles = f_path(path, sizeof(path), directory, "plan-roles.tsv") ? NULL : f_read(path, F_LIMIT); bool loaded = !wdr_load(&run, directory);
    if (loaded && roles && wdr_run_has(&run, "compiled.json") && over(&run)) {
        wdr_read_states(&run);
        for (size_t i = 0; i < run.count; i++) {
            struct step_row row; struct head head = {&run, run.steps[i].id, NULL, ""};
            if (strcmp(run.steps[i].kind, "spawn")) continue;
            if (step_row(&row, directory, "graph.tsv", "step", run.steps[i].id) && *(head.branch = row.field[ROW_BRANCH]) && only_verified(roles, head.branch)) retire(&head);
            step_row_free(&row);
        }
    }
    free(roles); wdr_free(&run);
    return loaded ? 0 : 1;
}
