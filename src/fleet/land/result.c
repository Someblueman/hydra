#define _XOPEN_SOURCE 700
#include "fleet/land/land.h"
#include "fleet/launch/launch.h"
#include "fleet/plan/plan.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include "fleet/head/head.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- the locks of a landing --- */

static bool lock_names(const struct subject *subject, char source[160], char target[160]) {
    return !f_format(source, 160, "integration_%s", subject->head.id) && !f_format(target, 160, "integration_target_%s", subject->head.project);
}
static bool take(const struct subject *subject, const char *lock, const char *operation) {
    char directory[F_PATH], pid[32];
    if (f_lock(lock, operation)) return true;
    if (f_format(directory, sizeof(directory), "%s/locks/%s.lock", f_home, lock)) return false;
    f_record_copy(directory, "pid", pid, sizeof(pid));
    return f_say_no(&subject->by, "busy", "land again once it has finished", "another landing or integration holds %s%s%s%s; nothing was changed", lock, *pid ? " (process " : "", pid, *pid ? ")" : "");
}
bool land_lock(const struct subject *subject) {
    char source[160], target[160];
    if (!lock_names(subject, source, target)) return f_say_failed(&subject->by);
    if (!take(subject, source, "land source operation")) return false;
    if (take(subject, target, "land target operation")) return true;
    f_unlock(source);
    return false;
}
void land_unlock(const struct subject *subject) {
    char source[160], target[160];
    if (lock_names(subject, source, target)) { f_unlock(target); f_unlock(source); }
}

/* --- one landing --- */

bool land_possible(const struct landing *landing) {
    const struct f_caller *by = &landing->subject.by; const char *branch = landing->subject.branch; char now[256], tip[COMMIT] = "", ref[300], next[600];
    branch_of(landing->target, now, sizeof(now));
    if (strcmp(now, landing->into)) {
        if (f_format(next, sizeof(next), "switch to %s, or pass --into %s", landing->into, now)) return false;
        return f_say_no(by, "target_changed", next, "the checkout is on '%s', not '%s'; nothing was changed", *now ? now : "a detached HEAD", landing->into);
    }
    if (!tracked_clean(landing->target)) return f_say_no(by, "dirty_target", "commit or stash them, then land again", "your checkout at %s has uncommitted changes to tracked files; nothing was changed", landing->target);
    if (merge_unfinished(landing->target)) return f_say_no(by, "unfinished_merge", "commit it or run git merge --abort, then land again", "a merge in your checkout at %s is not finished; nothing was changed", landing->target);
    if (f_format(ref, sizeof(ref), "refs/heads/%s", branch) || !commit_of(landing->target, ref, tip)) *tip = '\0';
    if (!strcmp(tip, landing->commit)) return true;
    if (f_format(next, sizeof(next), "review what changed on %s since the run; landing takes only the verified commit, so reset %s to it or run the plan again", branch, branch)) return false;
    return f_say_no(by, "worker_moved", next, "branch %s is at %s but its checks ran on %s; nothing was changed", branch, *tip ? tip : "nothing", landing->commit);
}
static size_t files_changed(const struct landing *landing) {
    char *base = git_answer(landing->target, (const char *const[]){"merge-base", "HEAD", landing->commit, NULL}), *line = NULL; struct git git; size_t size = 0, count = 0;
    if (git_open(&git, landing->target, -1, (const char *const[]){"diff", "--name-only", "-z", base ? base : "HEAD", landing->commit, NULL})) {
        while (getdelim(&line, &size, '\0', git.out) > 0) count++;
        (void)git_close(&git);
    }
    free(base); free(line);
    return count;
}
bool land_confirmed(const struct landing *landing, const char *what) {
    const char *alone = getenv("HYDRA_NONINTERACTIVE");
    if (!isatty(STDIN_FILENO) || (alone && *alone)) return true;
    printf("Merge %s (commit %.12s, %zu file(s) changed, %s) into %s at %s? [y/N] ", landing->subject.branch, landing->commit, files_changed(landing), what, landing->into, landing->target);
    (void)fflush(stdout);
    if (f_answered_yes()) return true;
    puts("Not landed; nothing was changed.");
    return false;
}
/* What git said, on one line. */
static void git_words(const struct archive *archive, char *words, size_t size) {
    char path[F_PATH], *text = f_path(path, sizeof(path), archive->directory, "merge.stderr") ? NULL : f_read(path, 1 << 20); size_t lines = 0;
    for (char *at = text; at && *at; at++) if (*at == '\n') { *at = ' '; if (++lines == 5) at[1] = '\0'; }
    (void)hydra_text_show(words, size, text ? text : "");
    free(text);
}
bool land_merge(const struct landing *landing) {
    const struct f_caller *by = &landing->subject.by; const struct merge merge = {.tree = landing->target, .commit = landing->commit, .message = landing->message}; struct archive archive; enum merge_end end; char words[1024], next[F_PATH + 200];
    if (!archive_make(&archive, &landing->subject, "land", landing->commit, landing->target)) return false;
    if ((end = merge_make(&merge, &archive)) == MERGE_DONE) return true;
    if (end == MERGE_STUCK) return f_say_no(by, "merge_failed", "inspect git status in your checkout", "the merge failed and the checkout could not be restored automatically; archive: %s", archive.directory);
    if (end == MERGE_CONFLICT) return f_say_no(by, "conflict", landing->next, "merging %s conflicts with %s; the merge was aborted and your checkout is unchanged", landing->subject.branch, landing->into);
    git_words(&archive, words, sizeof(words));
    if (f_format(next, sizeof(next), "correct what git names and land again; the full output is in %s", archive.directory)) return false;
    return f_say_no(by, "merge_failed", next, "git could not merge %s; your checkout is unchanged. It said: %s", landing->subject.branch, words);
}
void land_record(const struct landing *landing, const char *directory) {
    struct hydra_text text = {0}; char now[COMMIT], *line;
    if (!commit_of(landing->target, "HEAD", now)) *now = '\0';
    hydra_text_format(&text, "%s\t%s\t%s", landing->commit, landing->into, now);
    line = hydra_text_take(&text);
    if (!line || !f_record_put(directory, "landed", line)) fprintf(stderr, "Warning: where the result landed could not be saved in %s\n", directory);
    free(line);
}

/* --- what a plan run verified --- */

struct result { struct landing landing; char run[F_PATH], plan[65]; bool simulate, keep; };
static bool part_of_epic(const struct result *result, bool epic) {
    char named[256], next[400]; const struct subject *subject = &result->landing.subject;
    if (epic || !f_record_file(result->run, "epic")) return false;
    f_record_copy(result->run, "epic", named, sizeof(named));
    named[strcspn(named, "\t")] = '\0';
    if (!f_format(next, sizeof(next), "land the epic with hydra epic land %s", named)) (void)f_say_no(&subject->by, "epic_part", next, "%s is part of the epic %s; its result goes onto the epic's branch", subject->branch, named);
    return true;
}
static bool verified(struct result *result) {
    json_object *problem = plan_verified_commit(result->run, result->landing.subject.branch, result->landing.commit, result->plan);
    if (!problem) return true;
    fprintf(stderr, "Error: %s has no verified result to land (run %s):\n", result->landing.subject.branch, strrchr(result->run, '/') + 1);
    plan_diagnostics_print(problem, stderr);
    json_object_put(problem);
    return false;
}
static bool target_found(struct landing *landing, const struct land_how *how) {
    struct stat info; const struct f_caller *by = &landing->subject.by;
    if (how->epic) { if (f_copy(landing->target, F_PATH, how->epic)) return f_say_failed(by); } else f_project_root(landing->subject.head.project, landing->target);
    if ((!*landing->target || stat(landing->target, &info) || !S_ISDIR(info.st_mode)) && !f_project_checkout(landing->target)) return false;
    if (how->into) { if (f_copy(landing->into, sizeof(landing->into), how->into)) return f_say_failed(by); } else branch_of(landing->target, landing->into, sizeof(landing->into));
    return *landing->into || f_say_no(by, "detached_target", "switch to the branch to land into", "your checkout at %s is not on a branch", landing->target);
}
static bool found(struct result *result, const char *branch, const struct land_how *how) {
    struct subject *subject = &result->landing.subject; char records[F_PATH], project[64];
    if (!f_by_user(&subject->by, "land a plan result", "approve it from your own terminal with hydra plan approve, or in the control centre") || !subject_load(subject, branch)) return false;
    if (!f_project_directory(records, project)) return f_say_failed(&subject->by);
    run_of_branch(records, branch, result->run);
    if (!*result->run) return f_say_no(&subject->by, "no_plan_result", "land a worker branch a plan created, or use --gate <name> for a head gate", "no plan run created %s", branch);
    return !part_of_epic(result, how->epic != NULL) && verified(result) && target_found(&result->landing, how);
}
static void retire(const struct result *result) { head_retire(&result->landing.subject, result->keep); heads_retire(&result->landing.subject, result->run, result->keep); }
/* The target has the commit already: nothing is merged, and a record of where
 * it landed before stays. */
static int present(const struct result *result) {
    const struct landing *landing = &result->landing; char before[512];
    printf("%s is already merged: %s contains its verified commit %.12s. Nothing was changed there.\n", landing->subject.branch, landing->into, landing->commit);
    if (result->simulate) return 0;
    f_record_copy(result->run, "landed", before, sizeof(before));
    before[strcspn(before, "\t")] = '\0';
    if (strcmp(before, landing->commit)) land_record(landing, result->run);
    retire(result);
    return 0;
}
/* 1 when it merged, 0 when the target had it already, -1 when neither. */
static int land_held(struct result *result) {
    struct landing *landing = &result->landing; char message[700]; int status;
    if (!land_lock(&landing->subject)) return -1;
    landing->message = message;
    /* Another landing can have finished it while the question was open. */
    if (has_commit(landing->target, landing->commit)) status = 0;
    else status = !f_format(message, sizeof(message), "Land %s (Hydra plan %s, run %s)", landing->subject.branch, result->plan, strrchr(result->run, '/') + 1) && land_possible(landing) && land_merge(landing) ? 1 : -1;
    /* The run records where its result landed; the review reports it. */
    if (status > 0) land_record(landing, result->run);
    land_unlock(&landing->subject);
    return status;
}
int land_result(const char *branch, const struct land_how *how) {
    struct result result = {.landing = {.subject = {.by = {.command = "land"}}}, .simulate = how->simulate, .keep = how->keep}; struct landing *landing = &result.landing; char next[300], merge[COMMIT]; int status;
    if (!found(&result, branch, how) || !land_possible(landing)) return 1;
    if (has_commit(landing->target, landing->commit)) return present(&result);
    if (how->simulate) return merge_simulate(landing->target, landing->commit);
    if (f_format(next, sizeof(next), how->epic ? "resolve it there with git merge %s and commit" : "resolve it yourself with git merge %s, or ask the agent to rebase the work and run the plan again", landing->commit)) return 1;
    landing->next = next;
    /* The question can stay open for long, so no lock is held until it is
     * answered, and what was checked before it is checked again after. */
    if (!land_confirmed(landing, "verified by its plan run") || (status = land_held(&result)) < 0) return 1;
    if (!status) return present(&result);
    if (!commit_of(landing->target, "HEAD", merge)) *merge = '\0';
    printf("Landed %s into %s: merge commit %.12s of verified commit %.12s. Nothing was pushed.\n", branch, landing->into, merge, landing->commit);
    retire(&result);
    return 0;
}
