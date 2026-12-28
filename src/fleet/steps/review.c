#include "fleet/plan/plan_review.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* --- a review --- */

static bool is_commit(const char *text) { return *text && strspn(text, "0123456789abcdef") == strlen(text); }
/* The commit that an input names. */
static bool input_commit(const struct step *step, const char *name, char commit[80]) {
    f_record_copy(step->inputs, name, commit, 80);
    return is_commit(commit);
}
/* Puts the reviewer's own head on exactly the commit, whatever was there. */
static bool check_out(const struct step *step, const char *commit) {
    const char *const checkout[] = {"-c", "core.hooksPath=/dev/null", "checkout", "-q", "-f", "-B", step->head, commit, NULL}, *const clean[] = {"clean", "-ffdq", NULL},
        *const reset[] = {"-c", "core.hooksPath=/dev/null", "reset", "-q", "--hard", commit, NULL}, *const head[] = {"rev-parse", "HEAD", NULL};
    char *now; bool there;
    if (git_run(step->tree, -1, checkout) || git_run(step->tree, -1, clean) || git_run(step->tree, -1, reset)) return false;
    now = git_answer(step->tree, head); there = now && !strcmp(now, commit);
    free(now);
    return there;
}
static bool add_file(struct hydra_text *text, const char *directory, const char *name) {
    char path[F_PATH], *content = f_path(path, sizeof(path), directory, name) ? NULL : f_read(path, F_LIMIT); bool found = content != NULL;
    if (found) hydra_text_add(text, content);
    free(content);
    return found;
}
/* The step's prompt from the plan, which may name the input that holds it. */
static bool add_prompt(struct hydra_text *text, const struct step *step) {
    struct step_row profile; bool added = step_row(&profile, step->run.dir, "graph.tsv", "profile_args", step->id) && *profile.field[3] && !strchr(profile.field[3], '/') &&
        add_file(text, step->inputs, profile.field[3]);
    step_row_free(&profile);
    return added;
}
/* Makes the text the step's prompt, in a file of the attempt. */
static bool use_prompt(struct step *step, struct hydra_text *text, bool whole, const char *name) {
    char *prompt = hydra_text_take(text);
    bool used = whole && prompt && step_file(step, name, step->prompt) && !f_write(step->prompt, prompt, strlen(prompt), true);
    free(prompt);
    return used;
}
bool step_fix_start(struct step *step) {
    struct hydra_text text = {0}; bool whole = add_prompt(&text, step);
    hydra_text_add(&text, "\nThe review:\n");
    whole = whole && add_file(&text, step->inputs, "review");
    hydra_text_add(&text, "\n");
    return use_prompt(step, &text, whole, "fix-prompt");
}
/* The plan's prompt with the commits to compare, and the findings of the
 * review before when there was one. */
static bool review_start(struct step *step, const char *commit) {
    struct hydra_text text = {0}; char base[80]; bool whole;
    f_record_copy(step->run.dir, "base-commit", base, sizeof(base));
    if (!check_out(step, commit)) return false;
    whole = add_prompt(&text, step);
    hydra_text_format(&text, "\nThe work started from commit %s. The commit to review is %s.\nThe change is: git diff %s %s\n", base, commit, base, commit);
    if (step->round.turn == PLAN_ROUND_AGAIN) {
        hydra_text_add(&text, "\nAn earlier review of this work follows. Its author has worked on it since: check that every finding was dealt with, and that the change brought no new problem.\n\n");
        whole = whole && add_file(&text, step->inputs, "previous");
        hydra_text_add(&text, "\n");
    }
    return use_prompt(step, &text, whole, "review-prompt");
}
/* Records the verdict and throws away whatever the reviewer changed. */
bool step_review_finish(struct step *step, int status) {
    char commit[80], project[F_PATH], id[64];
    return f_project_directory(project, id) && plan_review_record(step->run.dir, project, step->id, step->attempt, status) && input_commit(step, "subject", commit) && check_out(step, commit);
}

/* --- before the step --- */

/* What was there before the first attempt; a retry keeps both. */
static bool agent_start(struct step *step, const char *commit) {
    if (!f_record_file(step->record, "ignored-before") && !step_note_ignored(step)) return false;
    if (!f_record_file(step->record, "start-commit") && !f_record_put(step->record, "start-commit", commit)) return false;
    return step->round.turn != PLAN_ROUND_FIX || step_fix_start(step);
}
#define IGNORED_NAMED 5
#define IGNORED_BYTES 300U
static bool note_ignored_left(const struct step *step) {
    struct hydra_text text = {0}; struct f_names left = step_ignored_left(step->run.dir, step->head, step->tree); char *names, shown[IGNORED_BYTES + 1]; bool saved = true;
    for (size_t i = 0; i < left.count && i < IGNORED_NAMED; i++) hydra_text_format(&text, "%s%s", i ? ", " : "", left.names[i]);
    if (left.count > IGNORED_NAMED) hydra_text_format(&text, " and %zu more", left.count - IGNORED_NAMED);
    names = hydra_text_take(&text);
    if (left.count) { (void)hydra_text_show(shown, sizeof(shown), names ? names : ""); saved = names && f_record_put(step->attempt, "head-ignored", shown); }
    free(names); f_names_free(&left);
    return saved;
}
/* A command starts on a commit, and vouches for that one only. */
static bool command_start(struct step *step) {
    if (!git_record_head(step->tree, step->attempt, "head-commit")) return false;
    return step->round.turn == PLAN_ROUND_SKIP || (step_note_tree(step) && note_ignored_left(step));
}
static bool subject(const struct step *step, char commit[80]) {
    static const char *const head[] = {"rev-parse", "HEAD", NULL}; char *now; bool known;
    if (step_does(step, "review")) return input_commit(step, "subject", commit);
    now = git_answer(step->tree, head); known = now && !f_copy(commit, 80, now);
    free(now);
    return known;
}
static bool find_tree(struct step *step) {
    struct f_head head;
    if (!f_head_of_branch(step->head, &head)) return false;
    f_record_copy(head.directory, "worktree", step->tree, sizeof(step->tree));
    return *step->tree && wdr_is_dir(step->tree);
}
bool step_prepare(struct step *step) {
    char commit[80];
    if (!find_tree(step)) return false;
    if (step_does(step, "merge") || step_does(step, "push") || step_does(step, "checks") || step_does(step, "away")) return true;
    if (!subject(step, commit) || !plan_round(step->run.dir, step->id, commit, &step->round)) return false;
    if (step_does(step, "agent")) return agent_start(step, commit);
    if (step_does(step, "review")) return step->round.turn == PLAN_ROUND_SKIP || review_start(step, commit);
    return command_start(step);
}

/* --- a round with nothing to do --- */

static bool copy_output(const struct step *step, const char *from, const char *name) {
    char source[F_PATH], target[F_PATH], *content; bool copied;
    if (f_path(source, sizeof(source), from, name) || f_path(target, sizeof(target), step->outputs, name) || !(content = f_read(source, F_LIMIT))) return false;
    copied = !f_write(target, content, strlen(content), true);
    free(content);
    return copied;
}
/* A repeated review keeps the approval of the one before it. */
static bool keep_review(const struct step *step) {
    char record[F_PATH], number[32], artifacts[F_PATH];
    if (f_format(record, sizeof(record), "%s/steps/%s", step->run.dir, step->round.source)) return false;
    f_record_copy(record, "authoritative-attempt", number, sizeof(number));
    return !f_format(artifacts, sizeof(artifacts), "%s/attempt-%s/artifacts", record, number) && copy_output(step, artifacts, "review") && copy_output(step, artifacts, "verdict");
}
/* Stands in for the step. */
int step_skip(struct step *step) {
    char text[sizeof(step->round.why) + 32];
    if (!f_record_put(step->attempt, "skipped", step->round.why)) return 1;
    printf("Skipped: %s.\n", step->round.why);
    if (step_does(step, "review")) return keep_review(step) ? 0 : 1;
    if (!step_does(step, "agent")) return 0;
    return !f_format(text, sizeof(text), "Nothing to fix: %s.", step->round.why) && f_record_put(step->outputs, step->round.result, text) ? 0 : 1;
}
