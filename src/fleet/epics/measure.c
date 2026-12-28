#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/land/merge.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ROUNDS 16

/* --- one commit --- */

/* A checkout of the commit to measure in, apart from the worktree, where work
 * goes on meanwhile. It is kept between measurements, with what builds left
 * there that Git ignores, so that a second build is a short one. */
static bool checked_out(const struct epic_measure *measure, const char *tree, int log) {
    const char *const move[] = {"-c", "core.hooksPath=/dev/null", "checkout", "--quiet", "--force", "--detach", measure->commit, NULL};
    const char *const make[] = {"-c", "core.hooksPath=/dev/null", "worktree", "add", "--quiet", "--force", "--detach", tree, measure->commit, NULL};
    char root[F_PATH];
    if ((f_record_file(tree, ".git") || f_record_directory(tree, ".git")) && !git_run(tree, log, move)) { (void)git_run(tree, log, (const char *const[]){"clean", "-fdq", NULL}); return true; }
    (void)f_remove_tree(tree);
    if (!epic_checkout(measure->by, root)) return false;
    (void)git_run(root, log, (const char *const[]){"worktree", "prune", NULL});
    return !git_run(root, log, make);
}
static bool checkout_logged(const struct epic_measure *measure, const char *tree) {
    char path[F_PATH]; int log = f_path(path, sizeof(path), measure->records, ".checkout.log") ? -1 : open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); bool done;
    done = log >= 0 && checked_out(measure, tree, log);
    if (log >= 0) close(log);
    if (!done) fprintf(stderr, "Git could not check out commit %s to measure the goal\n", measure->commit);
    return done;
}
bool epic_measure_commit(const struct epic_measure *measure) {
    char tree[F_PATH]; int here; bool done;
    if (f_path(tree, sizeof(tree), measure->directory, "goal/tree") || (f_record_directory(measure->records, ".") && f_remove_tree(measure->records)) || f_mkdirs(measure->records) || !checkout_logged(measure, tree)) return false;
    /* The criteria run in the checkout. */
    if ((here = open(".", O_RDONLY | O_CLOEXEC)) < 0) return false;
    (void)fflush(NULL);
    done = epic_criteria_run(measure->document, tree, measure->records);
    if (fchdir(here)) done = false;
    close(here);
    return done;
}

/* --- the goal of an epic --- */

bool epic_goal_due(const struct epic_ref *ref) {
    char tree[F_PATH]; struct epic *epic; bool due = false;
    if (!epic_has(ref, "approved.json") || !epic_tree(ref, tree) || !(epic = calloc(1, sizeof(*epic)))) return false;
    due = epic_load(epic, ref->by.records, ref->id, "approved.json", tree) && epic->criteria && !epic->current;
    epic_free(epic); free(epic);
    return due;
}
void epic_measure_detached(const struct epic_ref *ref) { epic_detached(&ref->by, (const char *const[]){"epic", "--measure", ref->id, NULL}); }

/* The output of earlier measurements is not kept; their results are. */
static void drop_logs(const char *goal, const char *commit) {
    struct f_names measured, files; char records[F_PATH];
    if (!f_names_load(&measured, goal, "")) return;
    for (size_t i = 0; i < measured.count; i++) {
        if (!strcmp(measured.names[i], commit) || !strcmp(measured.names[i], "tree") || f_path(records, sizeof(records), goal, measured.names[i]) || !f_record_directory(records, ".") || !f_names_load(&files, records, "")) continue;
        for (size_t j = 0; j < files.count; j++) {
            const size_t length = strlen(files.names[j]);
            if (length > 4 && !strcmp(files.names[j] + length - 4, ".log")) epic_forget(records, files.names[j]);
        }
        f_names_free(&files);
    }
    f_names_free(&measured);
}
static bool noted(const char *goal, const char *commit) {
    char before[COMMIT];
    f_record_copy(goal, "latest", before, sizeof(before));
    return (!*before || !strcmp(before, commit) || f_record_put(goal, "before", before)) && f_record_put(goal, "latest", commit);
}
/* Tells which criteria passed before the latest merges and fail now. */
static void tell_fallen(const struct epic_ref *ref) {
    struct epic *epic = calloc(1, sizeof(*epic)); struct hydra_text text = {0}; char *fell; bool open = epic && epic_open(ref, epic);
    for (size_t i = 0; open && i < epic->criteria; i++) if (epic->criterion[i].fell) hydra_text_format(&text, "%s%s", text.length ? ", " : "", epic->criterion[i].id);
    if ((fell = hydra_text_take(&text)) && *fell)
        epic_tell_owner(ref, "Hydra: in the epic %s, these criteria of the goal passed before the latest merge and fail now: %s. hydra epic status %s shows them. Tell the user.", ref->id, fell, ref->id);
    if (open) epic_free(epic);
    free(fell); free(epic);
}
static bool measure_now(const struct epic_ref *ref, const char *goal) {
    char tree[F_PATH], commit[COMMIT], file[F_PATH], records[F_PATH]; json_object *document; bool done;
    if (!epic_tree(ref, tree) || !commit_of(tree, "HEAD", commit) || f_path(records, sizeof(records), goal, commit) || f_path(file, sizeof(file), ref->directory, "approved.json") || !(document = plan_read(file))) return false;
    done = epic_measure_commit(&(struct epic_measure){&ref->by, ref->directory, records, commit, document}) && noted(goal, commit);
    json_object_put(document);
    if (!done) return false;
    drop_logs(goal, commit);
    tell_fallen(ref);
    return true;
}
bool epic_measure_goal(const struct epic_ref *ref, bool again, long tries) {
    char goal[F_PATH], lock[256]; bool done = true;
    if (!again && !epic_goal_due(ref)) return true;
    epic_own_environment();
    if (f_path(goal, sizeof(goal), ref->directory, "goal") || f_mkdirs(goal) || f_format(lock, sizeof(lock), "epic_goal_%s_%s", ref->by.project, ref->id)) return false;
    /* Whoever measures now looks at the branch again when it is done. */
    if (!f_lock_tries(lock, "measure the goal of an epic", tries)) return true;
    for (int round = 0; done && (again || epic_goal_due(ref)); again = false) done = round++ < ROUNDS && measure_now(ref, goal);
    f_unlock(lock);
    return done;
}
