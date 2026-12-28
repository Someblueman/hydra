#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_rounds.h"
#include "fleet/workflow/workflow_data.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Fix and review again. A rejected review goes back to the author a limited
 * number of times. The rounds are ordinary steps of the plan, so its graph,
 * its time limit and the approval cover all of them; a step that turns out not
 * to be needed is skipped when its turn comes. */

#define FIX_TIMEOUT 900

static bool is(const char *text, const char *value) { return text && value && !strcmp(text, value); }
static json_object *args_of(json_object *step) { return f_field(step, "args"); }
static json_object *draft_at(json_object *steps, size_t i) { return json_object_array_get_idx(steps, i); }
static const char *id_at(json_object *steps, size_t i) { return f_string(draft_at(steps, i), "id"); }

bool plan_rounds_number(json_object *value) {
    return json_object_is_type(value, json_type_int) && json_object_get_int64(value) >= 0 && json_object_get_int64(value) <= PLAN_ROUNDS;
}
int64_t plan_rounds_allowed(json_object *policy) {
    json_object *rounds = f_field(policy, "rounds");
    return rounds ? json_object_get_int64(rounds) : PLAN_ROUNDS_DEFAULT;
}

/* base, base-2, base-3 and so on: the first that no step has. The base is cut
 * so that the result is still an ID. */
static void free_id(json_object *steps, const char *base, char out[80]) {
    int length = (int)strlen(base) < 61 ? (int)strlen(base) : 61;
    while (length > 1 && (base[length - 1] == '-' || base[length - 1] == '_')) length--;
    (void)snprintf(out, 80, "%.*s", length, base);
    for (size_t n = 2; plan_find(steps, out); n++) (void)snprintf(out, 80, "%.*s-%zu", length, base, n);
}
static json_object *one_need(const char *id) {
    json_object *needs = json_object_new_array();
    json_object_array_add(needs, json_object_new_string(id));
    return needs;
}
/* A copy of step that waits for before and repeats step. */
static const char *add_again(json_object *out, json_object *all, json_object *step, const char *before) {
    json_object *copy = plan_canonical(step);
    char id[80];
    free_id(all, f_string(step, "first") ? f_string(step, "first") : f_string(step, "id"), id);
    if (!f_field(copy, "first")) f_string_add(copy, "first", f_string(step, "id"));
    f_string_add(copy, "repeats", f_string(step, "id")); f_string_add(copy, "id", id);
    json_object_object_add(copy, "needs", one_need(before)); json_object_object_del(copy, "rounds");
    json_object_array_add(all, json_object_get(copy)); json_object_array_add(out, copy);
    return f_string(copy, "id");
}
/* A command that saw the reviewed commit, and that the plan lists before the
 * review, sees every fix too. */
static bool on_subject(const struct plan_rounds *r, size_t i) {
    return i < r->review && r->branch[i] == r->branch[r->subject] && r->reach[i][r->subject];
}
static bool repeated(const struct plan_rounds *r, size_t i) { return on_subject(r, i) && f_field(draft_at(r->steps, i), "run"); }
/* The fix changes the branch, so it waits for all that looks at it as it is. */
static json_object *fix_needs(const struct plan_rounds *r, const char *review, int64_t round) {
    json_object *needs = one_need(review);
    for (size_t i = 0; round == 1 && i < r->review; i++)
        if (on_subject(r, i) && !r->reach[r->review][i]) json_object_array_add(needs, json_object_new_string(id_at(r->steps, i)));
    return needs;
}
static const char *add_fix(const struct plan_rounds *r, json_object *out, json_object *all, const char *review, int64_t round) {
    json_object *fix = json_object_new_object(), *subject = draft_at(r->steps, (size_t)r->subject);
    char base[80], id[80];
    (void)snprintf(base, sizeof(base), "%.60s-fix", id_at(r->steps, r->review));
    free_id(all, base, id);
    f_string_add(fix, "id", id); f_string_add(fix, "fixes", review); f_string_add(fix, "profile", r->author);
    f_string_add(fix, "agent", "fix");
    json_object_object_add(fix, "needs", fix_needs(r, review, round)); f_int_add(fix, "timeout", FIX_TIMEOUT);
    if (f_field(subject, "branch")) json_object_object_add(fix, "branch", json_object_get(f_field(subject, "branch")));
    json_object_array_add(all, json_object_get(fix)); json_object_array_add(out, fix);
    return f_string(fix, "id");
}
static void rename_text(json_object *owner, const char *key, const char *from, const char *to) {
    if (is(f_string(owner, key), from)) f_string_add(owner, key, to);
}
static json_object *renamed(json_object *list, const char *from, const char *to) {
    json_object *out = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(list); i++) {
        json_object *item = json_object_array_get_idx(list, i);
        json_object_array_add(out, is(f_text(item), from) ? json_object_new_string(to) : json_object_get(item));
    }
    return out;
}
/* What comes later takes the last round's result instead of the first's, and
 * does not use the branch while a round may still change it. */
static void take_last(const struct plan_rounds *r, size_t i, json_object *step, const char *fix, const char *last) {
    const char *subject = id_at(r->steps, (size_t)r->subject), *review = id_at(r->steps, r->review), *gate = id_at(r->steps, r->review + 1U);
    json_object *merge = f_field(step, "merge");
    if (r->branch[i] == r->branch[r->subject] && !r->reach[i][r->review]) {
        if (!f_field(step, "needs")) json_object_object_add(step, "needs", one_need(id_at(r->steps, i - 1U)));
        if (!plan_has(f_field(step, "needs"), gate)) json_object_array_add(f_field(step, "needs"), json_object_new_string(gate));
    }
    if (json_object_is_type(merge, json_type_array)) json_object_object_add(step, "merge", renamed(merge, subject, fix));
    if (!is(f_string(step, "verdict"), review)) return;
    f_string_add(step, "verdict", last);
    json_object_object_add(step, "needs", one_need(last));
}

struct round_ids { const char *fix, *review; json_object *latest[PLAN_STEPS]; };
static void add_round(const struct plan_rounds *r, json_object *out, json_object *all, struct round_ids *ids, int64_t round) {
    const char *before = ids->fix = add_fix(r, out, all, ids->review, round);
    for (size_t i = 0; i < r->review; i++) {
        if (!repeated(r, i)) continue;
        before = add_again(out, all, ids->latest[i], before);
        ids->latest[i] = plan_find(out, before);
    }
    ids->review = add_again(out, all, ids->latest[r->review], before);
    ids->latest[r->review] = plan_find(out, ids->review);
}
json_object *plan_rounds_expand(const struct plan_rounds *r) {
    json_object *out = json_object_new_array(), *all = json_object_new_array();
    int64_t rounds = json_object_get_int64(f_field(draft_at(r->steps, r->review), "rounds"));
    size_t count = json_object_array_length(r->steps);
    struct round_ids ids = {NULL, id_at(r->steps, r->review), {NULL}};
    for (size_t i = 0; i < count; i++) {
        json_object_array_add(all, json_object_get(draft_at(r->steps, i)));
        ids.latest[i] = draft_at(r->steps, i);
    }
    for (size_t i = 0; i <= r->review; i++) json_object_array_add(out, plan_canonical(draft_at(r->steps, i)));
    json_object_object_del(draft_at(out, r->review), "rounds");
    for (int64_t round = 1; round <= rounds; round++) add_round(r, out, all, &ids, round);
    for (size_t i = r->review + 1; i < count; i++) {
        json_object *step = plan_canonical(draft_at(r->steps, i));
        if (rounds) take_last(r, i, step, ids.fix, ids.review);
        json_object_array_add(out, step);
    }
    for (size_t i = 0; i < r->review; i++)
        for (size_t d = 0; repeated(r, i) && json_object_is_type(r->done, json_type_array) && d < json_object_array_length(r->done); d++)
            rename_text(draft_at(r->done, d), "check", id_at(r->steps, i), f_string(ids.latest[i], "id"));
    json_object_put(all);
    return out;
}

bool plan_rounds_recipe(json_object *args) {
    json_object *fixes = f_field(args, "fixes"), *repeats = f_field(args, "repeats");
    bool reviews = f_field(args, "review") != NULL, author = f_string(args, "profile") && !reviews;
    if (fixes && (repeats || !author || !plan_id(f_string(args, "fixes")))) return false;
    return !repeats || (plan_id(f_string(args, "repeats")) && (reviews || f_field(args, "argv")));
}
static bool takes(json_object *plan, const char *step, const char *input, const char *from, const char *output) {
    json_object *value = f_field(f_field(f_field(f_field(f_field(plan, "data"), "steps"), step), "inputs"), input);
    return is(f_string(value, "step"), from) && is(f_string(value, "output"), output);
}
/* A fix works on the branch whose commit the review it waits for rejected. */
static bool fix_fits(json_object *plan, json_object *step, json_object *review) {
    json_object *subject = plan_find(f_field(plan, "steps"), f_string(args_of(review), "review"));
    return plan_review_step(review) && plan_commits(step) && is(f_string(args_of(step), "head"), f_string(args_of(subject), "head")) &&
        takes(plan, f_string(step, "id"), "review", f_string(review, "id"), "review");
}
/* A next review reads the same work or later work on the same head: the gate
 * reads only its verdict, which has to speak for what the first one judged. */
static bool later_subject(json_object *steps, json_object *step, json_object *first, bool reach[PLAN_STEPS][PLAN_STEPS]) {
    int now = plan_index(steps, f_string(args_of(step), "review")), before = plan_index(steps, f_string(args_of(first), "review"));
    return now >= 0 && before >= 0 && (now == before || reach[now][before]) &&
        is(f_string(args_of(draft_at(steps, (size_t)now)), "head"), f_string(args_of(draft_at(steps, (size_t)before)), "head"));
}
/* A repeated step does what the first did, or its result could not stand in. */
static bool repeat_fits(json_object *plan, json_object *step, json_object *first) {
    json_object *args = args_of(step), *before = args_of(first);
    if (!is(f_string(args, "head"), f_string(before, "head"))) return false;
    if (f_field(args, "argv")) return f_field(before, "argv") && json_object_equal(f_field(args, "argv"), f_field(before, "argv"));
    return plan_review_step(first) && is(f_string(args, "profile"), f_string(before, "profile")) &&
        takes(plan, f_string(step, "id"), "previous", f_string(first, "id"), "review");
}
void plan_rounds_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *steps = f_field(plan, "steps");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = draft_at(steps, i);
        const char *fixes = f_string(args_of(step), "fixes"), *repeats = f_string(args_of(step), "repeats");
        int at = plan_index(steps, fixes ? fixes : repeats);
        if (!fixes && !repeats) continue;
        if (at >= 0 && reach[i][at] && (fixes ? fix_fits : repeat_fits)(plan, step, draft_at(steps, (size_t)at)) &&
            (fixes || !f_field(args_of(step), "review") || later_subject(steps, step, draft_at(steps, (size_t)at), reach))) continue;
        plan_error(errors, "steps.args", "invalid_round", fixes ?
                   "fixes names a review the step waits for, whose output review is its input review, and the step works on the reviewed head" :
                   "repeats names a step it waits for with the same head and argv, or for a review the same head and profile, its output review as the input previous, and the same step or a later one on the same head to review");
    }
}

/* Whether the first step ran on exactly this commit and changed nothing in it. */
static bool ran_on(const char *run, const char *step, const char *commit) {
    char attempt[F_PATH], path[F_PATH], *before = NULL, *after = NULL;
    bool same = !wd_producer_directory(run, step, attempt) && (before = f_read_line(attempt, "head-commit", 128)) &&
        (after = f_read_line(attempt, "head-commit-after", 128)) && is(before, commit) && is(after, commit) &&
        !f_path(path, sizeof(path), attempt, "head-changes") && access(path, F_OK);
    free(before); free(after);
    return same;
}
/* Whether the step has nothing to do, and why. */
static bool not_needed(const char *run, json_object *args, const char *source, const char *commit, char *why, size_t size) {
    const char *word;
    json_object *verdict;
    bool skip;
    if (f_field(args, "argv")) {
        (void)snprintf(why, size, "step %.64s passed on this commit", source);
        return ran_on(run, source, commit);
    }
    verdict = plan_review_read(run, source); word = f_string(verdict, "verdict");
    skip = f_field(args, "fixes") ? !is(word, "reject") : is(word, "approve") && is(f_string(verdict, "commit"), commit);
    (void)snprintf(why, size, "the review %.64s %s", source, is(word, "approve") ? "approved" : "gave no verdict");
    json_object_put(verdict);
    return skip;
}
static json_object *run_step(const char *run, const char *id, json_object **compiled) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), run, "compiled.json") || !(*compiled = plan_read(path))) return NULL;
    return plan_find(f_field(f_field(*compiled, "plan"), "steps"), id);
}
json_object *plan_again_cli(int argc, char **argv) {
    char why[128];
    json_object *compiled = NULL, *step = argc == 4 ? run_step(argv[1], argv[2], &compiled) : NULL, *args = args_of(step);
    const char *fixes = f_string(args, "fixes"), *source = fixes ? fixes : f_string(args, "repeats");
    if (step && source && not_needed(argv[1], args, source, argv[3], why, sizeof(why)))
        printf("skip\t%s\t%s\t%s\n", why, source, f_string(args, "result_file") ? f_string(args, "result_file") : "-");
    else if (step) puts(!source ? "run" : fixes ? "fix" : "again");
    json_object_put(compiled);
    return step ? NULL : plan_failure("workflow plan again", "invalid_step", "the run has no such step", "inspect the run directory");
}
char *plan_judged_review(const char *run, const char *gate) {
    json_object *compiled = NULL, *step = run_step(run, gate, &compiled); const char *review = plan_review_gate(step) ? f_string(args_of(step), "review") : NULL;
    char *copy = review ? strdup(review) : NULL;
    json_object_put(compiled);
    return copy;
}
json_object *plan_judges_cli(int argc, char **argv) {
    json_object *compiled = NULL, *step = argc == 3 ? run_step(argv[1], argv[2], &compiled) : NULL;
    if (plan_review_gate(step)) puts(f_string(args_of(step), "review"));
    json_object_put(compiled);
    return step ? NULL : plan_failure("workflow plan judges", "invalid_step", "the run has no such step", "inspect the run directory");
}
json_object *plan_policy_rounds_cli(int argc, char **argv) {
    json_object *policy = argc == 3 ? plan_read(argv[1]) : NULL;
    bool valid = policy && strlen(argv[2]) == 1 && argv[2][0] >= '0' && argv[2][0] <= '0' + PLAN_ROUNDS;
    if (valid) {
        f_int_add(policy, "rounds", argv[2][0] - '0');
        puts(json_object_to_json_string_ext(policy, JSON_C_TO_STRING_PLAIN));
    }
    json_object_put(policy);
    return valid ? NULL : plan_failure("workflow plan policy", "invalid_arguments", "the number of rounds is a whole number from 0 to 5", "run hydra plan policy --rounds <n>");
}
