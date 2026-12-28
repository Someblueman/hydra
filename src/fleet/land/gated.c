#define _XOPEN_SOURCE 700
#include "fleet/gate/gate.h"
#include "fleet/head/head.h"
#include "fleet/land/land.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <string.h>

/* A merge that needs an approved gate of the head: sync into the head, land
 * into the user's checkout. */
struct gated { struct subject subject; const char *gate, *from; char into[256], commit[COMMIT], target[F_PATH]; bool simulate; };

static bool gate_good(const struct gated *work) {
    return gate_approved(&work->subject, work->gate) || f_say_no(&work->subject.by, "gate_not_approved", "run hydra gate run and hydra gate approve on the head as it is now", "gate '%s' is not both passing and explicitly approved", work->gate);
}
static bool head_clean(const struct gated *work, const char *kind) {
    char label[512];
    return (!f_format(label, sizeof(label), "%s '%s'", kind, work->subject.branch) || !f_copy(label, sizeof(label), kind)) && tree_clean(&work->subject.by, work->subject.worktree, label);
}
static int merged(const struct gated *work, const struct merge *merge, struct archive *archive, const char *what) {
    enum merge_end end;
    if (!archive_make(archive, &work->subject, work->subject.by.command, merge->commit, merge->tree)) return 1;
    if ((end = merge_make(merge, archive)) == MERGE_DONE) return 0;
    if (end == MERGE_STUCK) (void)f_say_no(&work->subject.by, "merge_failed", "inspect git status there", "%s failed and automatic recovery is incomplete; archive: %s", work->subject.by.command, archive->directory);
    else if (end == MERGE_CONFLICT) (void)f_say_no(&work->subject.by, "conflict", "merge the two yourself where they conflict, then run the gate again", "%s conflict was aborted; %s restored; archive: %s", work->subject.by.command, what, archive->directory);
    else (void)f_say_no(&work->subject.by, "merge_failed", "read merge.stderr in the archive", "git refused the merge; %s is unchanged; archive: %s", what, archive->directory);
    return 1;
}

/* --- sync --- */

static int sync_held(struct gated *work, struct archive *archive) {
    const struct merge merge = {.tree = work->subject.worktree, .commit = work->commit, .ahead = true};
    if (!head_clean(work, "head") || !gate_good(work)) return 1;
    if (!commit_of(work->subject.worktree, work->from, work->commit)) return f_say_no(&work->subject.by, "ref_not_found", "name a branch, tag or commit of this repository", "source ref '%s' is unavailable", work->from) ? 0 : 1;
    if (work->simulate) return merge_simulate(work->subject.worktree, work->commit);
    if (merged(work, &merge, archive, "head")) return 1;
    if (f_record_put(work->subject.head.directory, "base-ref", work->commit)) return 0;
    (void)f_say_no(&work->subject.by, "write_failed", "check the free space and permissions of HYDRA_HOME", "sync merged but its new base could not be saved; archive: %s", archive->directory);
    return 1;
}
static bool lock_integration(const struct subject *subject, char lock[160], const char *operation) {
    if (f_format(lock, 160, "integration_%s", subject->head.id)) return f_say_failed(&subject->by);
    return f_lock(lock, operation) || f_say_no(&subject->by, "busy", "try again once it has finished", "another sync or landing of '%s' is running", subject->branch);
}
int sync_command(int argc, char **argv) {
    struct gated work = {.subject = {.by = {.command = "sync"}}}; struct archive archive; char lock[160]; const struct f_caller *by = &work.subject.by; int status;
    const struct f_option options[] = {{.name = "--from", .text = &work.from}, {.name = "--gate", .text = &work.gate}, {.name = "--dry-run", .flag = &work.simulate}, {.name = NULL}};
    if (!argc || !*argv[0]) return f_say_no(by, "invalid_input", "run hydra sync <head> --from <ref> --gate <name> [--dry-run]", "head is required") ? 0 : 1;
    if (!f_options(by, options, argc - 1, argv + 1)) return 1;
    if (!work.from || !work.gate) return f_say_no(by, "invalid_input", "name an approved verification gate and source ref", "--from and --gate are required") ? 0 : 1;
    if (!subject_load(&work.subject, argv[0]) || !lock_integration(&work.subject, lock, "sync operation")) return 1;
    status = 1;
    if (gate_hold(&work.subject, work.gate, "sync gate barrier")) { status = sync_held(&work, &archive); gate_let_go(&work.subject, work.gate); }
    f_unlock(lock);
    if (!status && !work.simulate) printf("Sync completed: %s\n", archive.run);
    return status;
}

/* --- land --gate --- */

static int land_held(struct gated *work, struct archive *archive) {
    const struct merge merge = {.tree = work->target, .commit = work->commit}; const struct f_caller *by = &work->subject.by; char now[256], label[512];
    branch_of(work->target, now, sizeof(now));
    if (strcmp(now, work->into)) return f_say_no(by, "target_changed", "switch to it, or name the current branch with --into", "land target '%s' is not the current branch '%s'", work->into, now) ? 0 : 1;
    if (f_format(label, sizeof(label), "target branch '%s'", work->into) || !head_clean(work, "source head") || !tree_clean(by, work->target, label) || !gate_good(work)) return 1;
    if (!commit_of(work->subject.worktree, "HEAD", work->commit)) return f_say_no(by, "git_failed", "run git status in its worktree", "the commit of '%s' cannot be read", work->subject.branch) ? 0 : 1;
    return work->simulate ? merge_simulate(work->target, work->commit) : merged(work, &merge, archive, "target");
}
static bool target_known(struct gated *work, const char *into) {
    if (!f_project_checkout(work->target)) return false;
    if (into) { if (f_copy(work->into, sizeof(work->into), into)) return f_say_failed(&work->subject.by); } else branch_of(work->target, work->into, sizeof(work->into));
    return *work->into || f_say_no(&work->subject.by, "invalid_input", "name the target branch with --into", "your checkout is not on a branch");
}
static int land_gated(struct gated *work, const char *branch, const char *into, bool keep) {
    const struct removal how = {TREE_ASK, "none"}; struct archive archive; int status = 1;
    if (!subject_load(&work->subject, branch) || !target_known(work, into) || !land_lock(&work->subject)) return 1;
    if (gate_hold(&work->subject, work->gate, "land gate barrier")) { status = land_held(work, &archive); gate_let_go(&work->subject, work->gate); }
    land_unlock(&work->subject);
    if (status || work->simulate) return status;
    (void)fflush(stdout);
    if (!keep && !head_remove(branch, &how)) return f_say_no(&work->subject.by, "teardown_failed", "remove it with hydra kill", "land succeeded but head teardown requires recovery") ? 0 : 1;
    printf("Land completed: %s\n", archive.run);
    return 0;
}
int land_command(int argc, char **argv) {
    struct gated work = {.subject = {.by = {.command = "land"}}}; const struct f_caller *by = &work.subject.by; const char *into = NULL; bool keep = false;
    const struct f_option options[] = {{.name = "--into", .text = &into}, {.name = "--gate", .text = &work.gate}, {.name = "--dry-run", .flag = &work.simulate}, {.name = "--keep-head", .flag = &keep}, {.name = NULL}};
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    if (!argc || !*argv[0]) return f_say_no(by, "invalid_input", "run hydra land <worker> [--into <branch>] [--dry-run] [--keep-head]", "head is required") ? 0 : 1;
    if (!f_options(by, options, argc - 1, argv + 1)) return 1;
    /* Landing reads and merges with the repository's own Git configuration. */
    f_git_isolate_config();
    /* Without a head gate, the gate is the plan run's verified commit. */
    if (work.gate) return land_gated(&work, argv[0], into, keep);
    return land_result(argv[0], &(struct land_how){into, NULL, work.simulate, keep});
}
