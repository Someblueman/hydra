#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/plan_rounds.h"
#include "fleet/plan/plan_push.h"
#include "fleet/task/task.h"
#include "fleet/plan/plan_simple_internal.h"
#include <stdio.h>
#include <string.h>
#define SIMPLE_REVIEW_LIMIT 8192U
#define SIMPLE_ID_LENGTH 24U

bool plan_simple(json_object *draft) {
    const char *form = f_string(draft, "plan");
    return form && !strcmp(form, PLAN_SIMPLE_FORM);
}

json_object *simple_texts(const char *first, const char *second) {
    json_object *array = json_object_new_array();
    if (first) json_object_array_add(array, json_object_new_string(first));
    if (second) json_object_array_add(array, json_object_new_string(second));
    return array;
}
static bool is_letter(char c) { return c >= 'a' && c <= 'z'; }
static bool is_alnum(char c) { return is_letter(c) || (c >= '0' && c <= '9'); }

void plan_slug(const char *text, const char *fallback, char out[65]) {
    size_t n = 0, word = 0; bool gap = false;
    for (const char *p = text ? text : ""; *p; p++) {
        char c = (*p >= 'A' && *p <= 'Z') ? (char)(*p - 'A' + 'a') : *p;
        if (!is_alnum(c)) { gap = n > 0; continue; }
        if (gap) { word = n; out[n++] = '-'; gap = false; }
        if (n >= SIMPLE_ID_LENGTH) { n = word; break; }
        out[n++] = c;
    }
    out[n] = '\0';
    if (!n) (void)f_copy(out, 65, fallback);
    else if (!is_letter(out[0])) { char copy[65]; (void)f_copy(copy, sizeof(copy), out); (void)f_format(out, 65, "%s-%.59s", fallback, copy); }
}

/* ID-work, with a long ID cut where the result is still a plan ID. */
static void default_worker(struct simple *s) {
    size_t length = strlen(s->id) < 59 ? strlen(s->id) : 59;
    if (length == 59 && !is_alnum(s->id[58])) length--;
    (void)snprintf(s->worker, sizeof(s->worker), "%.*s-work", (int)length, s->id);
}

static bool simple_header(struct simple *s) {
    const char *const keys[] = {"plan", "id", "objective", "worker", "context", "questions", "steps", "done_when", "host", NULL};
    json_object *draft = s->draft;
    if (!task_keys(draft, keys)) {
        plan_error(s->errors, "$", "invalid_plan", "a simple-1 plan has only plan, objective, steps and done_when, and optionally id, worker, host, context and questions; see hydra plan schema");
        return false;
    }
    if (!plan_text(f_field(draft, "objective"))) plan_error(s->errors, "objective", "invalid_plan", "objective must be text of 1 to 8192 bytes");
    if (f_field(draft, "id") && !plan_id(f_string(draft, "id"))) plan_error(s->errors, "id", "invalid_plan", "id must be lowercase letters and digits separated by single - or _, at most 64 characters");
    if (f_field(draft, "worker") && !plan_id(f_string(draft, "worker"))) plan_error(s->errors, "worker", "invalid_plan", "worker must be a branch name of lowercase letters and digits separated by single - or _");
    if (f_field(draft, "host") && !f_string(draft, "host")) plan_error(s->errors, "host", "invalid_host", "host is the name of a registered computer (hydra plan hosts lists them), any for whichever is free, or local");
    if (f_field(draft, "id")) (void)f_copy(s->id, sizeof(s->id), f_string(draft, "id"));
    else plan_slug(f_string(draft, "objective"), "plan", s->id);
    if (f_field(draft, "worker")) (void)f_copy(s->worker, sizeof(s->worker), f_string(draft, "worker"));
    else default_worker(s);
    s->steps = f_field(draft, "steps"); s->done = f_field(draft, "done_when");
    if (!plan_list(s->steps, 1, PLAN_STEPS - 1)) { plan_error(s->errors, "steps", "invalid_steps", "expected 1 to 63 steps"); return false; }
    s->count = json_object_array_length(s->steps);
    return true;
}

/* The agent of the steps that name none: the policy's, or the only one it
 * authorizes. */
static void policy_profile(struct simple *s) {
    json_object *tools = f_field(f_field(s->policy, "envelope"), "tools");
    const char *reviewer = f_string(s->policy, "review");
    size_t found = 0;
    if (!s->policy) { (void)f_copy(s->profile, sizeof(s->profile), "agent"); return; }
    if (plan_id(f_string(s->policy, "agent"))) { (void)f_copy(s->profile, sizeof(s->profile), f_string(s->policy, "agent")); return; }
    /* Validation reports a policy without a tools list. */
    for (size_t i = 0; json_object_is_type(tools, json_type_array) && i < json_object_array_length(tools); i++) {
        const char *tool = f_text(json_object_array_get_idx(tools, i));
        if (!tool || strncmp(tool, "profile:", 8) || !plan_id(tool + 8) || (reviewer && !strcmp(tool + 8, reviewer))) continue; /* The reviewer does not write. */
        if (found++ == 0) (void)f_copy(s->profile, sizeof(s->profile), tool + 8);
    }
    if (found != 1) s->profile[0] = '\0';
}

/* A review or a wait for checks becomes two steps: that one, and the gate
 * ID-verdict that asks the user unless the answer is good. Whatever waits for
 * the first waits for the gate. */
static json_object *gate_draft(json_object *review) {
    json_object *gate = json_object_new_object();
    char id[80];
    (void)snprintf(id, sizeof(id), "%.64s-verdict", f_string(review, "id") ? f_string(review, "id") : "");
    f_string_add(gate, "id", id); f_string_add(gate, "verdict", f_string(review, "id"));
    json_object_object_add(gate, "needs", simple_texts(f_string(review, "id"), NULL));
    if (f_field(review, "branch")) json_object_object_add(gate, "branch", json_object_get(f_field(review, "branch")));
    return gate;
}
static json_object *gated_needs(json_object *steps, json_object *needs) {
    json_object *out = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(needs); i++) {
        json_object *need = json_object_array_get_idx(needs, i), *step = f_text(need) ? plan_find(steps, f_text(need)) : NULL;
        char id[80];
        (void)snprintf(id, sizeof(id), "%.64s-verdict", f_text(need) ? f_text(need) : "");
        json_object_array_add(out, f_field(step, "review") || f_field(step, "checks") ? json_object_new_string(id) : json_object_get(need));
    }
    return out;
}
void simple_add_review(struct simple *s, json_object *review) {
    if (!f_field(review, "profile") && f_string(s->policy, "review")) f_string_add(review, "profile", f_string(s->policy, "review"));
    if (!f_field(review, "rounds")) f_int_add(review, "rounds", plan_rounds_allowed(s->policy));
    json_object_array_add(s->steps, review);
    json_object_array_add(s->steps, gate_draft(review));
}
/* Fields that only Hydra writes into a draft. */
static bool own_fields(json_object *step) {
    const char *const keys[] = {"verdict", "protect", "fixes", "repeats", "first"};
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) if (f_field(step, keys[k])) return true;
    return false;
}
static bool simple_expand(struct simple *s) {
    json_object *drafts = s->steps;
    s->steps = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(drafts); i++) {
        json_object *step = plan_canonical(json_object_array_get_idx(drafts, i)), *needs = f_field(step, "needs");
        if (own_fields(step)) {
            json_object_put(step);
            plan_error(s->errors, "steps", "invalid_step", "verdict, protect, fixes, repeats and first are not fields of a step; a review stops the run and sends work back by itself, and the user protects paths with hydra plan policy --protect");
            return false;
        }
        if (json_object_is_type(needs, json_type_array)) json_object_object_add(step, "needs", gated_needs(s->steps, needs));
        if (f_field(step, "review")) simple_add_review(s, step);
        else json_object_array_add(s->steps, step);
        if (f_field(step, "checks")) json_object_array_add(s->steps, gate_draft(step));
    }
    s->count = json_object_array_length(s->steps);
    if (s->count < PLAN_STEPS) return true;
    plan_error(s->errors, "steps", "invalid_steps", "expected at most 63 steps, where a review and checks count as two");
    return false;
}

bool simple_agent_at(struct simple *s, size_t i) { return f_field(json_object_array_get_idx(s->steps, i), "agent") != NULL; }
int simple_earlier_step(struct simple *s, size_t before, const char *id) {
    for (size_t j = 0; id && j < before; j++)
        if (!strcmp(f_string(json_object_array_get_idx(s->steps, j), "id"), id)) return (int)j;
    return -1;
}
static bool named_needs(struct simple *s, size_t i, json_object *needs, const char *path) {
    if (!plan_list(needs, 0, PLAN_STEPS)) { plan_error(s->errors, path, "invalid_step", "needs must list the IDs of earlier steps"); return false; }
    for (size_t k = 0; k < json_object_array_length(needs); k++) {
        int j = simple_earlier_step(s, i, f_text(json_object_array_get_idx(needs, k)));
        if (j < 0) { plan_error(s->errors, path, "missing_dependency", "needs may only name steps listed earlier in steps"); return false; }
        s->reach[i][j] = true;
    }
    return true;
}
/* The step a step without needs waits for, or -1: the step before it, or on a
 * branch of its own the step before it there, whose work alone it can see. */
int simple_default_need(struct simple *s, size_t i) {
    for (size_t j = i; j > 0; j--)
        if (!s->branch[i] || s->branch[j - 1] == s->branch[i]) return (int)j - 1;
    return -1;
}
bool simple_has(struct simple *s, size_t i, const char *kind) { return f_field(json_object_array_get_idx(s->steps, i), kind) != NULL; }
bool simple_review_at(struct simple *s, size_t i) { return simple_has(s, i, "review"); }
/* A step that asks the user: always, unless a review approves, or when a
 * protected path changed. */
bool simple_sends_at(struct simple *s, size_t i) { return simple_has(s, i, "push") || simple_has(s, i, "checks"); }
bool simple_asks_at(struct simple *s, size_t i) { return simple_has(s, i, "human") || simple_has(s, i, "verdict") || simple_has(s, i, "protect"); }
json_object *simple_merge_list(struct simple *s, size_t i) { return f_field(json_object_array_get_idx(s->steps, i), "merge"); }
size_t simple_merge_count(json_object *merge) { return merge ? json_object_array_length(merge) : 0; }
/* A merge step waits for every step it merges, whatever else it needs. */
static bool merge_needs(struct simple *s, size_t i, const char *path) {
    json_object *merge = simple_merge_list(s, i);
    for (size_t k = 0; k < simple_merge_count(merge); k++) {
        int j = simple_earlier_step(s, i, f_text(json_object_array_get_idx(merge, k)));
        if (j < 0 || !simple_agent_at(s, (size_t)j) || !s->branch[j]) {
            plan_error(s->errors, path, "invalid_merge", "merge lists agent steps from earlier in steps that have a branch of their own, in the order to merge them");
            return false;
        }
        s->reach[i][j] = true;
    }
    return true;
}
static bool step_needs(struct simple *s, size_t i, const char *path) {
    json_object *needs = f_field(json_object_array_get_idx(s->steps, i), "needs");
    int before = needs ? -1 : simple_default_need(s, i);
    if (needs && !named_needs(s, i, needs, path)) return false;
    if (before >= 0) s->reach[i][before] = true;
    if (simple_merge_list(s, i) && !merge_needs(s, i, path)) return false;
    for (size_t j = 0; j < i; j++)
        if (s->reach[i][j]) for (size_t k = 0; k < j; k++) s->reach[i][k] = s->reach[i][k] || s->reach[j][k];
    return true;
}
static bool run_strings(json_object *run) {
    if (!plan_list(run, 1, 64)) return false;
    for (size_t k = 0; k < json_object_array_length(run); k++)
        if (!json_object_is_type(json_object_array_get_idx(run, k), json_type_string)) return false;
    return true;
}
static bool distinct_ids(json_object *ids) {
    for (size_t i = 0; i < json_object_array_length(ids); i++) {
        const char *id = f_text(json_object_array_get_idx(ids, i));
        if (!plan_id(id)) return false;
        for (size_t j = 0; j < i; j++) if (!strcmp(id, f_text(json_object_array_get_idx(ids, j)))) return false;
    }
    return true;
}
/* Finds or adds the branch a step names; a step without one is on the worker's. */
static bool step_branch(struct simple *s, size_t i, json_object *step, const char *path) {
    const char *name = f_string(step, "branch");
    size_t b = 1;
    if (!f_field(step, "branch")) return true;
    if (!plan_id(name) || !strcmp(name, s->worker) || f_field(step, "merge")) {
        plan_error(s->errors, path, "invalid_step", "branch names a new branch of the step's own, of lowercase letters and digits separated by single - or _, other than the worker branch; a merge step runs on the worker branch and takes none");
        return false;
    }
    while (b < s->branch_count && strcmp(s->branches[b], name)) b++;
    if (b == s->branch_count) s->branches[s->branch_count++] = name;
    s->branch[i] = b;
    return true;
}
static bool timeout_ok(json_object *timeout) {
    return !timeout || (json_object_is_type(timeout, json_type_int) && json_object_get_int64(timeout) >= 1 && json_object_get_int64(timeout) <= 86400);
}
static bool agent_ok(json_object *agent) {
    const char *text = f_text(agent);
    return !agent || (json_object_is_type(agent, json_type_string) && text && *text && strlen(text) <= PLAN_PROMPT_LIMIT);
}
static bool review_ok(struct simple *s, json_object *step, const char *path) {
    json_object *review = f_field(step, "review");
    if (!json_object_is_type(review, json_type_string) || !plan_text(review) || strlen(f_text(review)) > SIMPLE_REVIEW_LIMIT) {
        plan_error(s->errors, path, "invalid_step", "review is what the reviewer looks at, as text of at most 8192 bytes"); return false;
    }
    if (f_field(step, "rounds") && !plan_rounds_number(f_field(step, "rounds"))) {
        plan_error(s->errors, path, "invalid_step", "rounds is how often rejected work goes back to its author, from 0 to 5"); return false;
    }
    if (f_field(step, "profile")) return true;
    plan_error(s->errors, path, "unsupported_profile", "a review names its reviewer with profile: an agent profile other than the one that writes the work, which the plan policy allows");
    return false;
}
/* A push names a branch on origin, and checks an earlier push. */
static bool send_ok(struct simple *s, json_object *step, const char *path) {
    json_object *request = f_field(step, "pull_request");
    if (f_field(step, "push") && !plan_push_branch(f_string(step, "push"), false)) {
        plan_error(s->errors, path, "invalid_step", "push is the branch on origin that Hydra pushes the work to, such as hydra/orders-api"); return false;
    }
    if (f_field(step, "checks") && !plan_id(f_string(step, "checks"))) { plan_error(s->errors, path, "invalid_step", "checks is the id of the push step whose commit has to be green"); return false; }
    if ((request && (!f_field(step, "push") || !json_object_is_type(request, json_type_boolean))) || f_field(step, "branch")) {
        plan_error(s->errors, path, "invalid_step", "pull_request is true or false and only fits a push step; push and checks take no branch of their own"); return false;
    }
    return true;
}
/* The timeout and profile a step may have beside what it does. */
static bool step_limits(struct simple *s, json_object *step, const char *path) {
    if (f_field(step, "rounds") && !f_field(step, "review")) { plan_error(s->errors, path, "invalid_step", "rounds only fits a review step"); return false; }
    if (!timeout_ok(f_field(step, "timeout"))) {
        plan_error(s->errors, path, "invalid_step", "timeout is whole seconds from 1 to 86400"); return false;
    }
    if (f_field(step, "profile") && ((!f_field(step, "agent") && !f_field(step, "review")) || !plan_id(f_string(step, "profile")))) { plan_error(s->errors, path, "invalid_step", "profile names an agent profile and only fits an agent or review step"); return false; }
    return true;
}
/* How many things the step does: it has to be one. */
static size_t recipes(json_object *step) {
    const char *const keys[] = {"agent", "run", "merge", "human", "review", "push", "checks"};
    size_t count = 0;
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) if (f_field(step, keys[k])) count++;
    return count;
}
/* A review, a push or a wait for checks, if the step is one. */
static bool answer_ok(struct simple *s, json_object *step, const char *path) {
    bool send = f_field(step, "push") || f_field(step, "checks") || f_field(step, "pull_request");
    return (!f_field(step, "review") || review_ok(s, step, path)) && (!send || send_ok(s, step, path));
}
static bool step_recipe(struct simple *s, json_object *step, const char *path) {
    json_object *agent = f_field(step, "agent"), *run = f_field(step, "run"), *merge = f_field(step, "merge"), *timeout = f_field(step, "timeout"), *human = f_field(step, "human");
    if (f_field(step, "verdict") || f_field(step, "protect")) return true; /* Hydra wrote it. */
    if (recipes(step) != 1) { plan_error(s->errors, path, "invalid_step", "each step has exactly one of agent (the worker's instructions), run (a command as an argv list), merge (the steps whose branches to merge), human (a question for the user), review (what another agent looks at), push (a branch on origin) or checks (the push step whose commit has to be green)"); return false; }
    if (!answer_ok(s, step, path)) return false;
    if (human && (!plan_question(human) || timeout)) { plan_error(s->errors, path, "invalid_step", "human is the question the user answers, as one line of at most 1000 bytes; it waits as long as the user needs, so it takes no timeout"); return false; }
    if (merge && (!plan_list(merge, 1, PLAN_STEPS) || !distinct_ids(merge))) { plan_error(s->errors, path, "invalid_step", "merge must list the IDs of agent steps, each once"); return false; }
    if (!agent_ok(agent)) {
        plan_error(s->errors, path, "invalid_step", "agent must be the worker's complete instructions as text, at most 32 KiB"); return false;
    }
    if (run && !run_strings(run)) { plan_error(s->errors, path, "invalid_step", "run must be a command as a list of 1 to 64 strings, for example [\"make\", \"check\"]"); return false; }
    return step_limits(s, step, path);
}
bool simple_step(struct simple *s, size_t i) {
    const char *const keys[] = {"id", "agent", "run", "merge", "human", "review", "push", "pull_request", "checks", "rounds", "verdict", "protect", "fixes", "repeats", "first", "branch", "needs", "timeout", "profile", NULL};
    json_object *step = json_object_array_get_idx(s->steps, i);
    const char *id = f_string(step, "id");
    char path[64];
    (void)snprintf(path, sizeof(path), "steps[%zu]", i);
    if (!task_keys(step, keys) || !plan_id(id) || !strcmp(id, SIMPLE_SPAWN) || simple_earlier_step(s, i, id) >= 0) {
        plan_error(s->errors, path, "invalid_step", "each step has a unique id (not spawn-worker) and only id, agent, run, merge, human, review, push or checks, branch, needs, timeout and profile, for a review rounds and for a push pull_request");
        return false;
    }
    if (!step_recipe(s, step, path) || !step_branch(s, i, step, path) || !step_needs(s, i, path)) return false;
    if (f_field(step, "agent") && !f_field(step, "profile") && !s->profile[0])
        plan_error(s->errors, path, "unsupported_profile", "the plan policy authorizes no single agent profile; name one with profile, or ask the user to allow it with hydra plan policy");
    return true;
}
/* The profile that fixes the work: its author, or after a merge the last agent
 * before it. */
static const char *fixer(struct simple *s, size_t review) {
    for (size_t i = review; i-- > 0;) {
        const char *profile = f_string(json_object_array_get_idx(s->steps, i), "profile");
        if (s->reach[review][i] && simple_agent_at(s, i)) return profile ? profile : s->profile;
    }
    return s->profile;
}
/* Writes the rounds of the first review that still has some into the steps. */
static bool write_rounds(struct simple *s, bool *found) {
    json_object *steps = s->steps;
    size_t i = 0;
    while (i < s->count && !json_object_get_int64(f_field(json_object_array_get_idx(steps, i), "rounds"))) i++;
    *found = i < s->count;
    if (!*found) return true;
    struct plan_rounds r = {.steps = steps, .done = s->done, .reach = s->reach, .branch = s->branch, .review = i, .subject = s->subject[i], .author = fixer(s, i)};
    s->steps = plan_rounds_expand(&r);
    json_object_put(steps);
    if (json_object_array_length(s->steps) < PLAN_STEPS) return true;
    plan_error(s->errors, "steps", "invalid_steps", "with the rounds of its reviews the plan has more than 63 steps; use fewer steps, or set rounds on its reviews");
    return false;
}
/* Takes the steps from the first push on out of the list: what the policy adds
 * comes before them. */
static json_object *take_tail(struct simple *s) {
    json_object *before = json_object_new_array(), *tail = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(s->steps); i++) {
        json_object *step = json_object_array_get_idx(s->steps, i);
        json_object_array_add(json_object_array_length(tail) || f_field(step, "push") ? tail : before, json_object_get(step));
    }
    json_object_put(s->steps);
    s->steps = before;
    return tail;
}
/* The push waits for all that comes before it, whatever it says it needs. */
static bool add_tail(struct simple *s, json_object *tail) {
    size_t count = json_object_array_length(tail);
    if (s->count + count >= PLAN_STEPS) { plan_error(s->errors, "steps", "invalid_steps", "the plan has more than 63 steps with what the plan policy adds; use fewer"); return false; }
    for (size_t i = 0; i < count; i++) {
        json_object *step = json_object_array_get_idx(tail, i);
        if (f_field(step, "agent") || f_field(step, "merge") || f_field(step, "review") || (i && f_field(step, "push"))) {
            plan_error(s->errors, "steps", "early_push", "nothing changes or reviews the work after it was pushed: place the push after those steps, and push once"); return false;
        }
        if (!i) json_object_object_add(step, "needs", simple_every_step(s));
        json_object_array_add(s->steps, json_object_get(step));
        if (!simple_step(s, s->count++)) return false;
    }
    simple_subjects(s);
    if (!count || s->subject[s->count - count] >= 0) return true;
    plan_error(s->errors, "steps", "invalid_push", "a push comes after the agent or merge step whose commit it pushes");
    return false;
}
static json_object *lower_steps(struct simple *s, json_object *tail, size_t before) {
    bool again = true;
    policy_profile(s);
    while (again) if (!simple_read_steps(s) || !simple_reviews_commit(s) || !write_rounds(s, &again)) return NULL;
    if (!simple_add_protected(s) || !add_tail(s, tail) || !simple_branches_joined(s)) return NULL;
    simple_subjects(s);
    if (!simple_done(s) || !simple_agents_checked(s) || json_object_array_length(s->errors) != before) return NULL;
    return simple_lowered_plan(s);
}
json_object *plan_simple_lower(json_object *draft, json_object *policy, json_object *errors) {
    static struct simple zero;
    struct simple s = zero;
    size_t before = json_object_array_length(errors);
    json_object *lowered = NULL;
    s.draft = draft; s.policy = policy; s.errors = errors;
    if (!simple_header(&s)) return NULL;
    s.done = s.done ? plan_canonical(s.done) : NULL; /* The rounds rename its checks. */
    if (simple_expand(&s)) {
        json_object *tail = take_tail(&s);
        lowered = lower_steps(&s, tail, before);
        json_object_put(tail);
    }
    json_object_put(s.steps); json_object_put(s.done);
    return lowered;
}

json_object *plan_lowered(json_object *draft, json_object *policy, json_object *errors) {
    return plan_simple(draft) ? plan_simple_lower(draft, policy, errors) : json_object_get(draft);
}
