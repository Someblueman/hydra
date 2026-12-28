#define _XOPEN_SOURCE 700
#include "fleet/land/merge.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- a checkout --- */

/* 1 when git status names anything, -1 when it cannot be read. */
static int status_of(const char *tree) {
    struct git git; bool any;
    if (!git_open(&git, tree, STDERR_FILENO, (const char *const[]){"status", "--porcelain=v1", NULL})) return -1;
    any = getc(git.out) != EOF;
    return git_close(&git) ? -1 : any;
}
bool tree_dirty(const char *tree) { return status_of(tree) != 0; }
bool tree_clean(const struct f_caller *by, const char *tree, const char *label) {
    struct stat info; int status;
    if (!*tree || stat(tree, &info) || !S_ISDIR(info.st_mode)) return f_say_no(by, "worktree_missing", "run hydra doctor", "%s worktree is unavailable", label);
    if ((status = status_of(tree)) < 0) return f_say_no(by, "git_failed", "run git status there", "%s status cannot be read; nothing was changed", label);
    return !status || f_say_no(by, "dirty_worktree", "commit, stash or remove what git status names there", "%s has dirty or untracked work; nothing was changed", label);
}
bool tracked_clean(const char *tree) {
    return !git_run(tree, -1, (const char *const[]){"diff", "--quiet", "HEAD", "--", NULL}) && !git_run(tree, -1, (const char *const[]){"diff", "--cached", "--quiet", "--", NULL});
}
bool merge_unfinished(const char *tree) { return !git_run(tree, -1, (const char *const[]){"rev-parse", "-q", "--verify", "MERGE_HEAD", NULL}); }
bool has_commit(const char *tree, const char *commit) { return !git_run(tree, -1, (const char *const[]){"merge-base", "--is-ancestor", commit, "HEAD", NULL}); }
void branch_of(const char *tree, char *branch, size_t size) {
    char *name = git_answer(tree, (const char *const[]){"branch", "--show-current", NULL});
    if (!name || f_copy(branch, size, name)) *branch = '\0';
    free(name);
}
bool commit_of(const char *tree, const char *name, char commit[COMMIT]) {
    struct hydra_text text = {0}; char *wanted, *found = NULL; bool good;
    hydra_text_format(&text, "%s^{commit}", name);
    if ((wanted = hydra_text_take(&text))) found = git_answer(tree, (const char *const[]){"rev-parse", "--verify", "--quiet", wanted, NULL});
    good = found && !f_copy(commit, COMMIT, found);
    free(wanted); free(found);
    return good;
}

/* --- a merge --- */

static int run_merge(const struct merge *merge, const struct archive *archive) {
    const char *args[9] = {"merge"}; char out[F_PATH], err[F_PATH]; int errors, status; size_t count = 1;
    if (!merge->ahead) args[count++] = "--no-ff";
    if (merge->message) { args[count++] = "-m"; args[count++] = merge->message; } else args[count++] = "--no-edit";
    args[count] = merge->commit;
    if (f_path(out, sizeof(out), archive->directory, "merge.stdout") || f_path(err, sizeof(err), archive->directory, "merge.stderr")) return -1;
    if ((errors = open(err, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0) return -1;
    status = git_save(merge->tree, out, errors, args);
    return close(errors) ? -1 : status;
}
static bool in_conflict(const char *tree) {
    struct git git; bool any;
    if (!git_open(&git, tree, -1, (const char *const[]){"diff", "--name-only", "--diff-filter=U", NULL})) return false;
    any = getc(git.out) != EOF;
    (void)git_close(&git);
    return any;
}
static bool put_back(const char *tree, const char *before) {
    char now[COMMIT];
    (void)git_run(tree, -1, (const char *const[]){"merge", "--abort", NULL});
    /* An abort needs the index; where only that is blocked, forget the merge. */
    if (merge_unfinished(tree) && tracked_clean(tree)) (void)git_run(tree, -1, (const char *const[]){"merge", "--quit", NULL});
    return commit_of(tree, "HEAD", now) && !strcmp(now, before) && tracked_clean(tree) && !merge_unfinished(tree);
}
enum merge_end merge_make(const struct merge *merge, const struct archive *archive) {
    static const char *const results[] = {"success", "recovered", "recovered", "recovery-required"}; char before[COMMIT]; enum merge_end end = MERGE_DONE;
    if (!commit_of(merge->tree, "HEAD", before)) return MERGE_REFUSED;
    if (run_merge(merge, archive)) {
        end = in_conflict(merge->tree) ? MERGE_CONFLICT : MERGE_REFUSED;
        if (!put_back(merge->tree, before)) end = MERGE_STUCK;
    }
    if (!f_record_put(archive->directory, "result", results[end])) fprintf(stderr, "Warning: how the merge ended could not be saved in %s\n", archive->directory);
    return end;
}
int merge_simulate(const char *tree, const char *commit) {
    if (git_run(tree, STDERR_FILENO, (const char *const[]){"merge-base", "HEAD", commit, NULL})) { fputs("Error: the two have no history in common, so git would refuse to merge them\n", stderr); return 1; }
    if (merge_would_conflict(tree, "HEAD", commit)) { puts("Merge simulation predicts a conflict"); return 1; }
    puts("Merge simulation completed without a predicted conflict");
    return 0;
}
