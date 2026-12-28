#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/land/land.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

/* What is merged, and where the words about it go. */
struct merging { struct epic_run *run; const struct epic_part *part; char own[F_PATH], log[F_PATH], before[COMMIT]; };

static bool nobody_answers(void) { f_git_isolate_config(); return !setenv("HYDRA_NONINTERACTIVE", "1", 1); }
static void leave_notes(const struct merging *merging) {
    epic_forget(merging->own, "problem");
    /* A part without notes still counts as merged. */
    (void)epic_handoff(&merging->run->epic, merging->part->id, *merging->before ? merging->before : "-");
}

/* --- the result of a plan --- */

static int merge_result(void *context) {
    const struct merging *merging = context; const char *tree = merging->run->tree;
    return nobody_answers() && !chdir(tree) ? land_result(merging->part->worker, &(struct land_how){.epic = tree}) : 1;
}
static void merge_plan(struct merging *merging) {
    char *why;
    if (!epic_apart(merging->log, merge_result, merging)) {
        leave_notes(merging);
        printf("Merged %s into the epic's branch.\n", merging->part->id);
        return;
    }
    why = epic_error_text(merging->log);
    epic_problem(merging->own, "in the epic's worktree %s: %s", merging->run->tree, why ? why : "");
    free(why);
}

/* --- an epic whose parts are all done --- */

struct inner { struct epic_ref ref; char tree[F_PATH], branch[256], commit[COMMIT], into[256], message[600], next[F_PATH + 700]; const char *target; };
static int merge_branch(void *context) {
    const struct inner *inner = context; struct landing landing = {.message = inner->message, .next = inner->next};
    return nobody_answers() && landing_make(&landing, inner->branch, inner->commit, inner->target, inner->into) && land_inner_epic(&landing) ? 0 : 1;
}
/* Its branch has nothing left that the outer epic lacks. */
static int retire(void *context) {
    const struct inner *inner = context; struct subject subject = {.by = {.command = "land"}};
    if (!nobody_answers() || !subject_load(&subject, inner->branch)) return 1;
    head_retire(&subject, false);
    return 0;
}
static bool describe(struct inner *inner, const struct merging *merging) {
    const struct epic_ref *outer = merging->run->ref; const char *child = merging->part->child;
    inner->target = merging->run->tree;
    branch_of(inner->target, inner->into, sizeof(inner->into));
    return *inner->into && commit_of(inner->tree, "HEAD", inner->commit) && !f_format(inner->branch, sizeof(inner->branch), "%s-epic", child) &&
        !f_format(inner->message, sizeof(inner->message), "Merge the epic %s as the part %s of %s", child, merging->part->id, outer->id) &&
        !f_format(inner->next, sizeof(inner->next), "merge %s into the epic %s in %s, commit there, and go on with hydra epic continue %s", inner->into, child, inner->tree, outer->id);
}
static bool landed_noted(const struct inner *inner) {
    char now[COMMIT], line[COMMIT * 2 + 260];
    return commit_of(inner->target, "HEAD", now) && !f_format(line, sizeof(line), "%s\t%s\t%s", inner->commit, inner->into, now) && f_record_put(inner->ref.directory, "landed", line);
}
static void merged_inner(const struct merging *merging, struct inner *inner) {
    leave_notes(merging);
    printf("Merged the epic %s into the epic's branch as its part %s.\n", inner->ref.id, merging->part->id);
    /* A goal that is still to be measured there keeps the worktree it is
     * measured from. */
    if (epic_goal_due(&inner->ref)) epic_measure_detached(&inner->ref);
    else (void)epic_apart(merging->log, retire, inner);
}
static void merge_inner(struct merging *merging) {
    struct inner inner; const char *child = merging->part->child; char *why;
    if (!epic_ref_to(&inner.ref, &merging->run->ref->by, child)) return;
    if (!epic_tree(&inner.ref, inner.tree)) { epic_problem(merging->own, "the worktree of the epic %s is not available; bring it back with hydra resume %s-epic", child, child); return; }
    if (!tracked_clean(inner.tree)) { epic_problem(merging->own, "the worktree %s of the epic %s has uncommitted changes; commit them there or undo them", inner.tree, child); return; }
    if (!describe(&inner, merging)) return;
    if (!epic_apart(merging->log, merge_branch, &inner) && landed_noted(&inner)) { merged_inner(merging, &inner); return; }
    why = epic_error_text(merging->log);
    epic_problem(merging->own, "the epic %s does not merge in the epic's worktree %s: %s", child, inner.target, why ? why : "");
    free(why);
}

void epic_merge(struct epic_run *run, size_t at) {
    struct merging merging = {.run = run, .part = &run->epic.part[at]}; const struct epic_ref *ref = run->ref; int log;
    if (f_format(merging.own, F_PATH, "%s/parts/%s", ref->directory, merging.part->id) || f_mkdirs(merging.own) || f_format(merging.log, F_PATH, "%s/.merge.XXXXXX", ref->directory) || (log = mkstemp(merging.log)) < 0) return;
    close(log);
    if (!commit_of(run->tree, "HEAD", merging.before)) *merging.before = '\0';
    run->stale = true;
    if (*merging.part->child) merge_inner(&merging); else merge_plan(&merging);
    (void)unlink(merging.log);
}
