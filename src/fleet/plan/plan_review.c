#define _POSIX_C_SOURCE 200809L
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_push.h"
#include "fleet/review_result.h"
#include "fleet/task/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The review gate. A review step runs an agent with another profile than the
 * authors' on a head of its own, where Hydra checked out one exact commit. An
 * approval-wait step that names the review lets the run go on when the verdict
 * is an approval, and otherwise asks the user. */

#define VERDICT_LINE "VERDICT:"
#define REASON_LIMIT 400U

static bool is(const char *text, const char *value) { return text && !strcmp(text, value); }
static json_object *args_of(json_object *step) { return f_field(step, "args"); }

bool plan_review_step(json_object *step) { return is(f_string(step, "kind"), "exec") && f_field(args_of(step), "review"); }
bool plan_review_gate(json_object *step) { return plan_human(step) && f_field(args_of(step), "review"); }
/* The first of the reviews that this one repeats. */
static const char *first_round(json_object *steps, json_object *step) {
    for (size_t i = 0; i < PLAN_STEPS && f_string(args_of(step), "repeats") && plan_find(steps, f_string(args_of(step), "repeats")); i++)
        step = plan_find(steps, f_string(args_of(step), "repeats"));
    return f_string(step, "id");
}
/* Only the rounds of one review share a head. */
static bool same_review(json_object *steps, json_object *a, json_object *b) {
    return plan_review_step(a) && plan_review_step(b) && is(first_round(steps, a), first_round(steps, b));
}
/* A gate reads the verdict, or a next round does, whose gate then counts. */
static bool judged_by(json_object *step, const char *review) {
    return is(plan_review_gate(step) ? f_string(args_of(step), "review") : plan_review_step(step) ? f_string(args_of(step), "repeats") : NULL, review);
}
static bool author(json_object *step) { return plan_commits(step) && f_string(args_of(step), "profile"); }

static void review_errors(json_object *steps, size_t i, json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *step = json_object_array_get_idx(steps, i), *args = args_of(step);
    const char *id = f_string(step, "id"), *head = f_string(args, "head"), *profile = f_string(args, "profile");
    json_object *input = f_field(f_field(f_field(f_field(f_field(plan, "data"), "steps"), id), "inputs"), "subject");
    json_object *subject = plan_find(steps, f_string(args, "review"));
    bool gated = false;
    char message[512];
    if (!plan_commits(subject) || !plan_spawns(steps, f_string(args_of(subject), "head")) || is(head, f_string(args_of(subject), "head")) ||
        !is(f_string(input, "step"), f_string(args, "review")) || !is(f_string(input, "output"), "commit") ||
        !is(f_string(plan_output(plan, id, "verdict"), "type"), "object"))
        plan_error(errors, "steps.args.review", "invalid_review", "a review runs on a head of its own, takes the commit output of the agent or merge step it names as its input subject, and declares an object output verdict");
    for (size_t j = 0; j < json_object_array_length(steps); j++) {
        json_object *other = json_object_array_get_idx(steps, j);
        const char *used = f_string(args_of(other), "head");
        if (judged_by(other, id)) gated = true;
        if (j != i && is(used, head) && !same_review(steps, step, other)) plan_error(errors, "steps.args.review", "invalid_review", "no other step uses the head of a review");
        if (!reach[i][j] || !author(other) || !is(f_string(args_of(other), "profile"), profile)) continue;
        (void)snprintf(message, sizeof(message), "the review %.64s is not independent: %.64s also wrote the work, in step %.64s; "
                       "review with another profile, which the user chooses with hydra plan policy --review <profile>",
                       id, profile, f_string(other, "id"));
        plan_error(errors, "steps.args.profile", "review_not_independent", message);
    }
    if (!gated) plan_error(errors, "steps.args.review", "unused_review", "an approval-wait step has to name this review, or its verdict stops nothing");
}
static void gate_errors(json_object *steps, size_t i, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *args = args_of(json_object_array_get_idx(steps, i)), *review = plan_find(steps, f_string(args, "review"));
    json_object *subject = plan_find(steps, f_string(args_of(review), "review"));
    int at = plan_index(steps, f_string(args, "review"));
    if (!plan_review_step(review) || at < 0 || !reach[i][at] || !is(f_string(args, "head"), f_string(args_of(subject), "head")))
        plan_error(errors, "steps.args.review", "invalid_review", "a gate needs the review it names and has the head whose commit was reviewed");
}
void plan_review_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *steps = f_field(plan, "steps");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        if (plan_review_step(step)) review_errors(steps, i, plan, reach, errors);
        else if (plan_review_gate(step)) gate_errors(steps, i, reach, errors);
    }
}

int plan_last_commit(json_object *steps, const char *head, bool reach[PLAN_STEPS][PLAN_STEPS]) {
    int last = -1;
    for (int i = 0; i < (int)json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, (size_t)i);
        if (plan_commits(step) && is(f_string(args_of(step), "head"), head) && (last < 0 || reach[i][last])) last = i;
    }
    return last;
}
/* The user's standing rule: the commit that lands was reviewed by this profile. */
void plan_review_required(json_object *plan, json_object *policy, json_object *errors) {
    const char *profile = f_string(policy, "review"), *head = plan_result_head(plan);
    json_object *steps = f_field(plan, "steps");
    bool reach[PLAN_STEPS][PLAN_STEPS];
    char message[256];
    int last;
    if (!profile) return;
    plan_reachability(steps, reach, NULL);
    last = head ? plan_last_commit(steps, head, reach) : -1;
    for (size_t i = 0; last >= 0 && i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        if (plan_review_step(step) && is(f_string(args_of(step), "profile"), profile) &&
            is(f_string(args_of(step), "review"), f_string(json_object_array_get_idx(steps, (size_t)last), "id"))) return;
    }
    (void)snprintf(message, sizeof(message), "the plan policy requires that %.64s reviews the last commit of the result; add that review, or the user changes it with hydra plan policy --review", profile);
    plan_error(errors, "steps", "review_required", message);
}

/* One printable line of at most size - 1 bytes, cut between characters. */
static void one_line(const char *text, size_t length, char *out, size_t size) {
    size_t n = length < size - 1U ? length : size - 1U;
    while (n && n < length && ((unsigned char)text[n] & 0xC0U) == 0x80U) n--;
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)text[i] < 32 || text[i] == 127 ? ' ' : text[i];
    out[n] = '\0';
    plan_clean(out, false);
}
static bool decoration(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '*' || c == '`' || c == '#' || c == '_' || c == '-'; }
/* The line from start to end without the Markdown around it. */
static size_t bare(const char **start, const char *end) {
    while (*start < end && decoration(**start)) (*start)++;
    while (end > *start && decoration(end[-1])) end--;
    return (size_t)(end - *start);
}
static const char *verdict_of(const char *line, size_t length) {
    size_t n = strlen(VERDICT_LINE);
    if (length <= n || strncmp(line, VERDICT_LINE, n)) return NULL;
    line += n; length -= n;
    while (length && decoration(*line)) { line++; length--; }
    if (length == 7 && !strncmp(line, "APPROVE", 7)) return "approve";
    if (length == 6 && !strncmp(line, "REJECT", 6)) return "reject";
    return NULL;
}
/* The verdict is the last line that is not empty, and only a line of exactly
 * that form counts; the reason is the first one. */
const char *plan_review_verdict(const char *text, char *reason, size_t size) {
    const char *verdict = NULL;
    reason[0] = '\0';
    for (const char *line = text; *line;) {
        const char *end = line + strcspn(line, "\n"), *start = line;
        size_t length = bare(&start, end);
        if (length) {
            verdict = verdict_of(start, length);
            if (!reason[0] && !verdict) one_line(start, length, reason, size);
        }
        line = *end ? end + 1 : end;
    }
    return verdict ? verdict : "none";
}

static char *attempt_model(const char *project, const char *attempt) {
    char log[F_PATH], *model = NULL;
    json_object *agent = review_attempt_agent(project, attempt, log);
    if (f_string(agent, "model")) model = strdup(f_string(agent, "model"));
    json_object_put(agent);
    return model;
}
/* False when an author reported the reviewer's model, true when every author
 * reported another one, and NULL when a model is unknown. */
static json_object *independence(const char *run, const char *project, json_object *plan, const char *step, const char *model) {
    json_object *steps = f_field(plan, "steps");
    bool reach[PLAN_STEPS][PLAN_STEPS], known = model != NULL, same = false;
    int at = plan_index(steps, step);
    plan_reachability(steps, reach, NULL);
    for (size_t i = 0; at >= 0 && model && i < json_object_array_length(steps); i++) {
        json_object *other = json_object_array_get_idx(steps, i);
        char attempt[F_PATH], *used = NULL;
        if (!reach[at][i] || !author(other)) continue;
        if (!plan_attempt_directory(run, f_string(other, "id"), attempt)) used = attempt_model(project, attempt);
        if (!used) known = false;
        else if (!strcmp(used, model)) same = true;
        free(used);
    }
    return same ? json_object_new_boolean(false) : known ? json_object_new_boolean(true) : NULL;
}
static char *review_text(const char *outputs) {
    char path[F_PATH], *text = NULL, *kept;
    size_t length;
    FILE *in = f_path(path, sizeof(path), outputs, "review") ? NULL : fopen(path, "rb");
    if (!(kept = calloc(1, PLAN_REVIEW_TEXT + 1U))) { if (in) (void)fclose(in); return NULL; }
    length = in ? fread(kept, 1, PLAN_REVIEW_TEXT, in) : 0;
    /* A review that does not fit ends without its verdict line. */
    if (in) (void)fclose(in);
    for (size_t i = 0; i < length; i++) if (!kept[i]) kept[i] = ' ';
    text = kept;
    return text;
}
/* review-record <run> <project> <step> <attempt> <exit>: turns what the
 * reviewer wrote into the step's review and verdict outputs. */
json_object *plan_review_record_cli(int argc, char **argv) {
    char path[F_PATH], outputs[F_PATH], commit[65], reason[REASON_LIMIT], *text = NULL, *subject = NULL, *model = NULL;
    json_object *compiled = NULL, *plan, *step, *out = NULL, *result = NULL;
    const char *verdict;
    if (argc != 6 || f_path(path, sizeof(path), argv[1], "compiled.json") || !(compiled = plan_read(path))) goto done;
    plan = f_field(compiled, "plan"); step = plan_find(f_field(plan, "steps"), argv[3]);
    if (!plan_review_step(step) || f_path(outputs, sizeof(outputs), argv[4], "outputs") || f_path(path, sizeof(path), argv[4], "inputs") ||
        !(subject = f_read_line(path, "subject", 128)) || f_copy(commit, sizeof(commit), subject) || !(text = review_text(outputs))) goto done;
    verdict = plan_review_verdict(text, reason, sizeof(reason));
    /* An agent that failed did not finish its review, whatever it wrote. */
    if (strcmp(argv[5], "0")) verdict = "none";
    if (!*text) (void)snprintf(text, PLAN_REVIEW_TEXT, "The reviewer left no review.\n");
    model = attempt_model(argv[2], argv[4]);
    out = json_object_new_object();
    f_int_add(out, "schema_version", 1); f_string_add(out, "reviewer", f_string(args_of(step), "profile"));
    json_object_object_add(out, "model", model ? json_object_new_string(model) : NULL);
    f_string_add(out, "commit", commit); f_string_add(out, "subject", f_string(args_of(step), "review")); f_string_add(out, "verdict", verdict);
    json_object_object_add(out, "independent", independence(argv[1], argv[2], plan, argv[3], model));
    f_string_add(out, "reason", reason);
    if (f_path(path, sizeof(path), outputs, "review") || f_write(path, text, strlen(text), true)) goto done;
    if (f_path(path, sizeof(path), outputs, "verdict") ||
        f_write(path, json_object_to_json_string_ext(out, JSON_C_TO_STRING_PLAIN), strlen(json_object_to_json_string_ext(out, JSON_C_TO_STRING_PLAIN)), true)) goto done;
    result = f_success("workflow plan review-record", json_object_get(out));
done:
    json_object_put(out); json_object_put(compiled); free(text); free(subject); free(model);
    return result ? result : plan_failure("workflow plan review-record", "review_unrecorded", "the review could not be recorded", "inspect the review step's attempt directory");
}

json_object *plan_review_read(const char *run, const char *step) {
    char attempt[F_PATH], path[F_PATH];
    if (!step || plan_attempt_directory(run, step, attempt) || f_path(path, sizeof(path), attempt, "artifacts/verdict")) return NULL;
    return f_read_json(path, 16U * 1024U);
}
static void reviewer_name(json_object *verdict, char *out, size_t size) {
    const char *model = f_string(verdict, "model"), *reviewer = f_string(verdict, "reviewer");
    (void)snprintf(out, size, "%.64s (%s%.100s)", reviewer ? reviewer : "The reviewer", model ? "model " : "model unknown", model ? model : "");
}
static void rejected_question(const char *who, const char *commit, const char *reason, char *out, size_t size) {
    const char *separator = reason && *reason ? " | " : "";
    (void)snprintf(out, size, "%s rejects commit %.12s: %s%sAccept the work anyway?", who, commit, reason ? reason : "", separator);
}
static void gate_question(json_object *verdict, const char *commit, char *out, size_t size) {
    const char *word = f_string(verdict, "verdict"), *reviewed = f_string(verdict, "commit");
    char who[256];
    reviewer_name(verdict, who, sizeof(who));
    if (!is(reviewed, commit))
        (void)snprintf(out, size, "The code changed after %s reviewed commit %.12s. Go on with commit %.12s, which was not reviewed?", who, reviewed ? reviewed : "?", commit);
    else if (is(word, "approve"))
        (void)snprintf(out, size, "%s approves commit %.12s, but the same model wrote the work. Accept this review?", who, commit);
    else if (is(word, "reject"))
        rejected_question(who, commit, f_string(verdict, "reason"), out, size);
    else
        (void)snprintf(out, size, "%s gave no verdict on commit %.12s. Go on without a review?", who, commit);
}
/* What a protected-paths gate asks about the work of the whole run. */
static bool protected_answer(const char *run, json_object *step, char *const argv[], char *text, size_t size) {
    char *base = f_read_line(run, "base-commit", 128);
    int asks = base ? plan_protect_question(step, argv[1], base, argv[0], text, size) : -1;
    free(base);
    if (!asks) puts("pass\tprotected.unchanged");
    else if (asks > 0) printf("ask\t%s\n", text);
    return asks >= 0;
}
/* What a gate asks about the checks of the pushed commit. */
static bool checks_answer(const char *run, json_object *step, const char *commit, char *text, size_t size) {
    int asks = plan_checks_question(run, step, commit, text, size);
    if (!asks) puts("pass\tchecks.passed");
    else if (asks > 0) printf("ask\t%s\n", text);
    return asks >= 0;
}
/* question <run> <step> <commit> <worktree>: "ask<TAB>question" for what a gate
 * asks the user about the commit its head is on, or "pass<TAB>event" when the
 * run may go on without an answer. */
json_object *plan_question_cli(int argc, char **argv) {
    char path[F_PATH], text[PLAN_QUESTION_LIMIT + 1];
    json_object *compiled = NULL, *step = NULL, *verdict = NULL, *independent = NULL;
    bool printed = false;
    if (argc == 5 && !f_path(path, sizeof(path), argv[1], "compiled.json") && (compiled = plan_read(path)))
        step = plan_find(f_field(f_field(compiled, "plan"), "steps"), argv[2]);
    if (plan_review_gate(step) && (verdict = plan_review_read(argv[1], f_string(args_of(step), "review")))) {
        bool same = json_object_object_get_ex(verdict, "independent", &independent) && independent && !json_object_get_boolean(independent);
        gate_question(verdict, argv[3], text, sizeof(text));
        if (is(f_string(verdict, "verdict"), "approve") && is(f_string(verdict, "commit"), argv[3]) && !same)
            puts("pass\treview.approved");
        else printf("ask\t%s\n", text);
        printed = true;
    } else if (plan_protect_gate(step)) {
        printed = protected_answer(argv[1], step, argv + 3, text, sizeof(text));
    } else if (plan_checks_gate(step)) {
        printed = checks_answer(argv[1], step, argv[3], text, sizeof(text));
    } else if (plan_human(step) && plan_question(f_field(args_of(step), "question"))) {
        printf("ask\t%s\n", f_string(args_of(step), "question"));
        printed = true;
    }
    json_object_put(verdict); json_object_put(compiled);
    return printed ? NULL : plan_failure("workflow plan question", "no_question", "the step has no question or its review was not recorded", "inspect the run directory");
}
