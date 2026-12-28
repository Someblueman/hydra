#include "fleet/away/away.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool said(const struct step *step, const char *source, const char *const conflicts) {
    if (!conflicts) { fprintf(stderr, "Git could not merge the work of step %s into %s; see this step's output.\n", source, step->head); return false; }
    fprintf(stderr, "Merging the work of step %s into %s conflicts in:\n%s"
            "Hydra undid that merge and stopped the run. Every branch is kept; resolve it yourself, or plan the work so that these files change on one branch only.\n", source, step->head, conflicts);
    return false;
}
#define CONFLICTS_SHOWN 20
/* The files in conflict, one to a line, to free; NULL when there are none. */
static char *conflicts(const char *tree) {
    static const char *const unmerged[] = {"-c", "core.quotePath=false", "diff", "--name-only", "--diff-filter=U", NULL};
    struct hydra_text text = {0}; struct git git; char *line = NULL; size_t size = 0, count = 0;
    if (!git_open(&git, tree, -1, unmerged)) return NULL;
    while (count < CONFLICTS_SHOWN && getline(&line, &size, git.out) > 0) { hydra_text_format(&text, "  %s", line); count++; }
    free(line);
    if (!git_close(&git) && count) return hydra_text_take(&text);
    hydra_text_free(&text);
    return NULL;
}
/* Hooks, signing and recorded conflict resolutions are off, so the same
 * commits always merge the same way. */
static bool merge_one(struct step *step, const char *plan, const char *source) {
    static const char *const undo[] = {"merge", "--abort", NULL}; struct hydra_text text = {0}; const char *who[GIT_IDENTITY]; char commit[80], *message, *left; bool merged;
    f_record_copy(step->inputs, source, commit, sizeof(commit));
    if (!*commit || strspn(commit, "0123456789abcdef") != strlen(commit)) { fprintf(stderr, "Step %s recorded no commit to merge.\n", source); return false; }
    git_identity(step->tree, who);
    hydra_text_format(&text, "Hydra plan %s: %s merges %s", plan, step->id, source); message = hydra_text_take(&text);
    if (!message) return false;
    const char *const argv[] = {f_hydra, "exec", "--exit-code", "--branch", step->head, "--timeout", step->row.field[ROW_TIMEOUT], "--",
        "git", "-c", "rerere.enabled=false", "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null", who[0], who[1], who[2], who[3],
        "merge", "--no-ff", "--no-edit", "-m", message, commit, NULL};
    merged = !step_hydra(step, (char *const *)argv);
    free(message);
    if (merged) return true;
    left = conflicts(step->tree);
    (void)git_run(step->tree, -1, undo);
    if (left) step_event(step, "step.merge_conflict", source);
    (void)said(step, source, left);
    free(left);
    return false;
}
/* Merges the commit that each listed step recorded into the head, in the
 * listed order. A conflict is undone and fails the step; the merges before it
 * stay on the head's branch, and the other branches are never changed. */
int step_merge(struct step *step) {
    struct step_row plan = {0}; char *sources = strdup(step->rest), *rest = NULL; bool good = sources && step_row(&plan, step->run.dir, "graph.tsv", "workflow", NULL);
    for (char *source = good ? strtok_r(sources, ",", &rest) : NULL; source && good; source = strtok_r(NULL, ",", &rest)) good = merge_one(step, plan.field[1], source);
    step_row_free(&plan); free(sources);
    return good ? 0 : 1;
}
int step_away(struct step *step) { return away_run(step->run.dir, step->tree, strtol(step->row.field[ROW_TIMEOUT], NULL, 10)) ? 0 : 1; }
