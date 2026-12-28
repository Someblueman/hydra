#define _XOPEN_SOURCE 700
#include "fleet/integrate/integrate.h"
#include "fleet/state/project.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <stdlib.h>
#include <string.h>

bool bound_find(struct bound *bound, const struct f_caller *by, const struct request *request) {
    const char *prefix = "refs/heads/"; bool whole = !strncmp(request->target, prefix, strlen(prefix));
    if (!commit_of(NULL, request->base, bound->base)) return f_say_no(by, "ref_not_found", "name a commit, tag or branch with --base", "base ref is unavailable");
    if (f_format(bound->target_ref, sizeof(bound->target_ref), "%s%s", whole ? "" : prefix, request->target) || git_run(NULL, -1, (const char *const[]){"check-ref-format", bound->target_ref, NULL}))
        return f_say_no(by, "invalid_input", "name a branch with --target", "target must be an explicit local branch ref");
    return commit_of(NULL, bound->target_ref, bound->target) || f_say_no(by, "ref_not_found", "name a branch of this repository with --target", "target ref is unavailable");
}

static void print_claims(const struct f_caller *by, const char *head) {
    char claims[F_PATH], path[F_PATH]; struct f_names names;
    if (f_path(claims, sizeof(claims), by->records, "claims") || !f_names_load(&names, claims, "claim_")) return;
    for (size_t i = 0; i < names.count; i++) {
        char *pattern, *access;
        if (f_path(path, sizeof(path), claims, names.names[i]) || !f_record_is(path, "owner-head", head)) continue;
        pattern = f_record_text(path, "path-pattern"); access = f_record_text(path, "access");
        printf("    claim: %s (%s)\n", pattern ? pattern : "", access ? access : "");
        free(pattern); free(access);
    }
    f_names_free(&names);
}
static bool paths_of(struct f_names *paths, const char *base, const char *commit) {
    struct git git; bool good;
    if (!git_open(&git, NULL, 2, (const char *const[]){"diff", "--name-only", "-z", base, commit, NULL})) return false;
    good = names_read(paths, git.out);
    good = !git_close(&git) && good;
    names_order(paths);
    return good;
}
static int by_name(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }
/* What earlier candidates changed too; then all of it is what they changed. */
static bool print_overlaps(struct f_names *seen, const struct f_names *paths) {
    bool good = true; size_t before = seen->count;
    for (size_t i = 0; i < paths->count; i++)
        if (before && bsearch(&paths->names[i], seen->names, before, sizeof(*seen->names), by_name)) printf("    overlap: %s (path overlap is not proof of conflict)\n", paths->names[i]);
    for (size_t i = 0; good && i < paths->count; i++) good = names_add(seen, paths->names[i]);
    return good;
}
static bool print_candidate(const struct f_caller *by, const struct request *request, const struct bound *bound, const struct candidates *all, size_t at, struct f_names *seen) {
    const struct candidate *candidate = &all->rows[at]; char *shared = git_answer(NULL, (const char *const[]){"merge-base", bound->base, candidate->commit, NULL}); struct f_names paths = {0}; bool good;
    if (!shared) return f_say_no(by, "git_failed", "integrate work that starts from the target", "candidate '%s' shares no commit with the base", candidate->branch);
    printf("  candidate %zu: %s %s (recorded-base=%s, merge-base=%s)\n", at + 1, candidate->branch, candidate->commit, candidate->base, shared);
    free(shared);
    for (size_t i = 0; request->train && i < request->gates.count; i++) printf("    candidate gate: %s\n", request->gates.names[i]);
    print_claims(by, candidate->head);
    good = paths_of(&paths, bound->base, candidate->commit) && print_overlaps(seen, &paths);
    /* names_order also takes out what both have. */
    names_order(seen);
    f_names_free(&paths);
    for (size_t i = 0; good && i < at && strcmp(all->rows[i].commit, candidate->commit); i++)
        if (merge_would_conflict(".", all->rows[i].commit, candidate->commit)) printf("    predicted conflict: %s with %s\n", candidate->commit, all->rows[i].commit);
    return good || f_say_no(by, "git_failed", "run git fsck", "the changes of candidate '%s' cannot be read", candidate->branch);
}
static void print_gates(const struct f_names *gates) {
    for (size_t i = 0; i < gates->count; i++) printf("  required gate: %s\n", gates->names[i]);
    if (!gates->count) puts("  required gates: none configured");
}
int integrate_preview(const struct f_caller *by, const struct request *request) {
    struct bound bound; struct candidates found; struct f_names seen = {0}; char tree[F_PATH]; bool good = bound_find(&bound, by, request);
    if (!good) return 1;
    good = candidates_select(&found, by, request->selector) && (f_project_tree(by->project, "integration-<run-id>", tree) || f_say_failed(by));
    if (good) printf("Integration dry-run\n  mode: %s\n  selector: %s\n  base: %s (%s)\n  target ref: %s (%s)\n", request->train ? "train" : "integration", request->selector, request->base, bound.base, bound.target_ref, bound.target);
    for (size_t i = 0; good && i < found.count; i++) good = print_candidate(by, request, &bound, &found, i, &seen);
    if (good && !request->train) print_gates(&request->gates);
    if (good) printf("  planned integration worktree: %s\nNo worktrees or refs were created or changed.\n", tree);
    candidates_free(&found); f_names_free(&seen);
    return good ? 0 : 1;
}
