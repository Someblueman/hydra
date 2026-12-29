#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/plan_push.h"
#include "fleet/task/task.h"
#include "fleet/plan/plan_simple_internal.h"
#include <stdio.h>
#include <string.h>

/* The rules a short plan is held to before it is written out in full. */
/* A step that leaves a commit. */
static bool commits_at(struct simple *s, size_t i) { return simple_agent_at(s, i) || simple_merge_list(s, i); }
/* Whether a merge step brings in what step j left on its branch. */
static bool merges(struct simple *s, size_t merge, size_t j) {
    json_object *list = simple_merge_list(s, merge);
    for (size_t k = 0; k < simple_merge_count(list); k++) {
        size_t last = (size_t)simple_earlier_step(s, merge, f_text(json_object_array_get_idx(list, k)));
        if (s->branch[last] == s->branch[j] && (last == j || s->reach[last][j])) return true;
    }
    return false;
}
/* Whether step i's checkout holds what step j, which it waits for, left. */
static bool sees(struct simple *s, size_t i, size_t j) {
    if (s->branch[i] == s->branch[j]) return true;
    for (size_t m = 0; !s->branch[i] && m <= i; m++)
        if ((m == i || s->reach[i][m]) && merges(s, m, j)) return true;
    return false;
}
/* Every branch starts from the approved commit, so waiting for work on another
 * branch does not bring it in. */
static bool sees_needs(struct simple *s, size_t i, const char *path) {
    char message[512];
    for (size_t j = 0; j < i; j++) {
        if (!s->reach[i][j] || !commits_at(s, j) || sees(s, i, j)) continue;
        (void)snprintf(message, sizeof(message), "this step waits for %.64s but would not see its work, which is on another branch: "
                       "every branch starts from the approved commit; %s",
                       f_string(json_object_array_get_idx(s->steps, j), "id"),
                       s->branch[i] ? "put both on one branch, or do not wait for it" : "merge that step first, or put both on one branch");
        plan_error(s->errors, path, "unmerged_dependency", message);
        return false;
    }
    return true;
}
/* Whether an agent step's work reaches the worker branch, or would be lost. */
static bool merged_later(struct simple *s, size_t i) {
    if (!s->branch[i] || !simple_agent_at(s, i)) return true;
    for (size_t m = i + 1; m < s->count; m++) if (merges(s, m, i)) return true;
    return false;
}
bool simple_branches_joined(struct simple *s) {
    char path[64];
    for (size_t i = 0; i < s->count; i++) {
        (void)snprintf(path, sizeof(path), "steps[%zu]", i);
        if (!sees_needs(s, i, path)) return false;
        if (merged_later(s, i)) continue;
        plan_error(s->errors, path, "unmerged_step", "no merge step brings this agent step's branch into the worker branch, so its work would not land; add a merge step that lists the branch's last agent step");
        return false;
    }
    return true;
}

/* Each check runs after an agent or merge step and checks the commit the last such step left. */
void simple_subjects(struct simple *s) {
    for (size_t i = 0; i < s->count; i++) {
        s->subject[i] = -1;
        for (size_t j = 0; j < i; j++) if (s->reach[i][j] && commits_at(s, j)) s->subject[i] = (int)j;
    }
}
bool simple_done(struct simple *s) {
    const char *const keys[] = {"criterion", "check", NULL};
    if (!plan_list(s->done, 1, 64)) { plan_error(s->errors, "done_when", "invalid_collection", "done_when lists 1 to 64 criteria, each with the run step that checks it"); return false; }
    for (size_t i = 0; i < json_object_array_length(s->done); i++) {
        json_object *item = json_object_array_get_idx(s->done, i);
        int step = simple_earlier_step(s, s->count, f_string(item, "check"));
        char path[64];
        (void)snprintf(path, sizeof(path), "done_when[%zu]", i);
        if (!task_keys(item, keys) || !plan_text(f_field(item, "criterion")) || step < 0 || !simple_has(s, (size_t)step, "run")) {
            plan_error(s->errors, path, "invalid_record", "each criterion is text and check names a run step"); return false;
        }
        if (s->branch[step]) { plan_error(s->errors, path, "invalid_verification", "a check runs on the worker branch, whose commit lands; leave out its branch and place it after the merge step"); return false; }
        if (s->subject[step] < 0) { plan_error(s->errors, path, "invalid_verification", "a check must come after an agent or merge step, so it checks the commit that step left"); return false; }
        s->check[step] = true;
    }
    return true;
}

/* A review looks at the commit the last agent or merge step before it left. */
bool simple_reviews_commit(struct simple *s) {
    char path[64];
    for (size_t i = 0; i < s->count; i++) {
        const char *id = f_string(json_object_array_get_idx(s->steps, i), "id");
        if (!simple_review_at(s, i) || (s->subject[i] >= 0 && strlen(id) <= 56 && strlen(id) + strlen(s->worker) <= 63)) continue;
        (void)snprintf(path, sizeof(path), "steps[%zu]", i);
        plan_error(s->errors, path, "invalid_review", s->subject[i] < 0 ? "a review comes after the agent or merge step whose commit it looks at" :
                   "the id of a review and the worker branch have at most 63 characters together, since they name the reviewer's branch");
        return false;
    }
    return true;
}
/* Whether the profile the policy requires reviews the commit that lands. */
static bool required_review(struct simple *s, const char *profile) {
    int last = -1;
    for (size_t i = 0; i < s->count; i++) if (!s->branch[i] && commits_at(s, i)) last = (int)i;
    for (size_t i = 0; i < s->count; i++)
        if (simple_review_at(s, i) && s->subject[i] == last && !strcmp(f_string(json_object_array_get_idx(s->steps, i), "profile"), profile)) return true;
    return last < 0;
}
json_object *simple_every_step(struct simple *s) {
    json_object *ids = json_object_new_array();
    for (size_t i = 0; i < s->count; i++) json_object_array_add(ids, json_object_get(f_field(json_object_array_get_idx(s->steps, i), "id")));
    return ids;
}
/* Adds the gate for the paths the policy protects, last of all: the user is
 * asked once, about what lands. */
bool simple_add_protected(struct simple *s) {
    json_object *paths = f_field(s->policy, "protected"), *gate;
    if (!paths) return true;
    if (s->count + 1U >= PLAN_STEPS) { plan_error(s->errors, "steps", "invalid_steps", "the gate for protected paths does not fit; use at most 62 steps"); return false; }
    gate = json_object_new_object();
    f_string_add(gate, "id", SIMPLE_PROTECTED);
    json_object_object_add(gate, "protect", json_object_get(paths));
    json_object_object_add(gate, "needs", simple_every_step(s));
    json_object_array_add(s->steps, gate);
    return simple_step(s, s->count++);
}
/* Adds the review the policy requires after everything else, so that it costs
 * nothing when a check fails. */
bool simple_add_required(struct simple *s) {
    json_object *review;
    size_t from = s->count;
    if (!plan_id(f_string(s->policy, "review")) || required_review(s, f_string(s->policy, "review"))) return true;
    if (s->count + 2U >= PLAN_STEPS) { plan_error(s->errors, "steps", "invalid_steps", "the review that the plan policy requires does not fit; use at most 61 steps"); return false; }
    review = json_object_new_object();
    f_string_add(review, "id", SIMPLE_REQUIRED_REVIEW); f_string_add(review, "review", SIMPLE_REQUIRED_TEXT);
    json_object_object_add(review, "needs", simple_every_step(s));
    simple_add_review(s, review);
    s->count += 2U;
    return simple_step(s, from) && simple_step(s, from + 1U);
}

/* What the last agent or merge step leaves is what lands, so a check must follow every one. */
bool simple_agents_checked(struct simple *s) {
    char path[64];
    for (size_t i = 0; i < s->count; i++) {
        bool checked = !commits_at(s, i);
        for (size_t j = i + 1; j < s->count && !checked; j++) checked = s->check[j] && s->reach[j][i];
        if (checked) continue;
        (void)snprintf(path, sizeof(path), "steps[%zu]", i);
        plan_error(s->errors, path, "unchecked_step", "no check runs after this step, so its work would land unchecked; add a run step after it and name that step in done_when");
        return false;
    }
    return true;
}

/* Branches run side by side as far as the policy allows. */
int64_t simple_parallel_steps(struct simple *s) {
    json_object *allowed = f_field(f_field(s->policy, "envelope"), "parallelism");
    int64_t most = allowed ? json_object_get_int64(allowed) : SIMPLE_PARALLEL;
    if (s->branch_count == 1 || most < 1) return 1;
    return most < (int64_t)s->branch_count ? most : (int64_t)s->branch_count;
}
json_object *simple_branch_writes(const char *branch) {
    char text[80];
    (void)snprintf(text, sizeof(text), "%s:*", branch);
    return simple_texts(text, NULL);
}
