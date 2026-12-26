#include "fleet/support/json.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_push.h"
#include "fleet/plan/plan_rounds.h"
#include <string.h>

static bool overlap(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b), n = na < nb ? na : nb;
    const char *ca = strchr(a, ':'), *cb = strchr(b, ':');
    if (ca && ca[1] == '*' && ca[2] == '\0') return !strncmp(a, b, (size_t)(ca-a)+1);
    if (cb && cb[1] == '*' && cb[2] == '\0') return !strncmp(b, a, (size_t)(cb-b)+1);
    return !strncmp(a, b, n) && (na == nb || (na < nb ? b[n] : a[n]) == '/');
}
static bool delivery_role(json_object *plan, json_object *d, const char *role) {
    const char *destination = f_string(d, "destination");
    if (!destination || !role) return false;
    if (f_number_is(plan, "schema_version", 2) && !strcmp(destination, "intermediate")) return true;
    return !strcmp(role, "compose") && !strcmp(destination, "run-artifact");
}
static bool executable_recipe(json_object *plan, json_object *step, const char *method) {
    return f_number_is(plan, "schema_version", 2) || !method || (strcmp(method, "executable") && strcmp(method, "command")) ||
        f_field(f_field(step, "args"), "argv");
}
/* A command check's report is written by Hydra from its exit status and the
 * commit it ran on, so it is schema 1 only and its subject is the commit an
 * agent step on the same head recorded. */
static bool known_method(json_object *plan, const char *method) {
    if (!method) return false;
    if (!strcmp(method, "command")) return f_number_is(plan, "schema_version", 1);
    return !strcmp(method, "executable") || !strcmp(method, "assessment");
}
static void command_subject(json_object *plan, json_object *check, json_object *step, json_object *producer, const char *output, json_object *errors) {
    const char *method = f_string(check, "method");
    const char *head = f_string(f_field(step, "args"), "head"), *agent_head = f_string(f_field(producer, "args"), "head");
    if (!method || strcmp(method, "command")) return;
    if (!output || strcmp(output, "commit") || !plan_commits(producer) || !head || !agent_head || strcmp(head, agent_head) ||
        !plan_spawns(f_field(plan, "steps"), head))
        plan_error(errors, "checks", "invalid_verification", "a command check runs on a head the plan creates and consumes the commit output of an agent or merge step on that head");
}
static void check_ownership(json_object *requirements, const char *check, json_object *errors) {
    if (!check) return; /* Missing IDs are rejected by structural validation. */
    for (size_t i = 0; i < json_object_array_length(requirements); i++) {
        const char *owner = f_string(json_object_array_get_idx(requirements, i), "check");
        if (owner && !strcmp(owner, check)) return;
    }
    plan_error(errors, "checks", "orphan_check", "each check must own at least one requirement so its report can claim valid coverage");
}
static void coverage(json_object *plan, json_object *errors) {
    json_object *deliverables = f_field(plan, "deliverables"), *requirements = f_field(plan, "requirements"), *checks = f_field(plan, "checks"), *steps = f_field(plan, "steps");
    size_t i, j;
    for (i = 0; i < json_object_array_length(deliverables); i++) {
        json_object *d = json_object_array_get_idx(deliverables, i), *producer = plan_find(steps, f_string(d, "step")); bool covered = false;
        const char *role = f_string(producer, "role");
        if (!plan_text(f_field(d, "description")) || !plan_id(f_string(d, "output")) || !delivery_role(plan, d, role) ||
            !plan_output(plan, f_string(d, "step"), f_string(d, "output")))
            plan_error(errors, "deliverables", "missing_composition", "each final deliverable needs a compose step, declared output and run-artifact destination");
        for (j = 0; j < json_object_array_length(requirements); j++) {
            const char *id = f_string(json_object_array_get_idx(requirements, j), "deliverable");
            if (id && !strcmp(id, f_string(d, "id"))) covered = true;
        }
        if (!covered) plan_error(errors, "deliverables", "uncovered_deliverable", "each deliverable needs a requirement and check");
    }
    for (i = 0; i < json_object_array_length(checks); i++) {
        json_object *c = json_object_array_get_idx(checks, i), *d = plan_find(deliverables, f_string(c, "deliverable")), *step = plan_find(steps, f_string(c, "step"));
        const char *method = f_string(c, "method"), *role = f_string(step, "role"), *input = f_string(c, "input");
        json_object *ref = input && f_string(c, "step") ? f_field(f_field(f_field(f_field(f_field(plan, "data"), "steps"), f_string(c, "step")), "inputs"), input) : NULL;
        json_object *report = plan_output(plan, f_string(c, "step"), f_string(c, "report"));
        const char *producer = f_string(ref, "step"), *name = f_string(ref, "output");
        if (!known_method(plan, method))
            plan_error(errors, "checks", "unsupported_evaluation", "evaluation methods are executable, assessment and (schema 1) command; human judgment needs a separate authorized stage");
        command_subject(plan, c, step, plan_find(steps, producer), name, errors);
        if (!d || !role || strcmp(role, "verify") || !plan_text(f_field(c, "definition")) || !plan_id(input) || !plan_id(f_string(c, "report")) ||
            !producer || !name || !f_string(d, "step") || !f_string(d, "output") || strcmp(producer, f_string(d, "step")) || strcmp(name, f_string(d, "output")) ||
            !f_string(report, "type") || strcmp(f_string(report, "type"), "object") ||
            json_object_array_length(f_field(step, "writes")))
            plan_error(errors, "checks", "invalid_verification", "a verify step must consume the exact composed artifact, declare an object report and no repository writes");
        if (!executable_recipe(plan, step, method))
            plan_error(errors, "checks", "invalid_evaluator", "executable checks require an argv recipe; agent assessment is a distinct method");
        check_ownership(requirements, f_string(c, "id"), errors);
    }
    for (i = 0; i < json_object_array_length(requirements); i++) {
        json_object *r = json_object_array_get_idx(requirements, i), *d = plan_find(deliverables, f_string(r, "deliverable")), *c = plan_find(checks, f_string(r, "check"));
        if (!plan_text(f_field(r, "criterion")) || !d || !c || !f_string(c, "deliverable") || strcmp(f_string(c, "deliverable"), f_string(d, "id")))
            plan_error(errors, "requirements", "uncovered_requirement", "every requirement needs an explicit criterion and a check for its final deliverable");
    }
}
static void write_conflicts(json_object *writes, json_object *other_writes, json_object *errors) {
    size_t a, b;
    for (a = 0; a < json_object_array_length(writes); a++) for (b = 0; b < json_object_array_length(other_writes); b++)
        if (overlap(f_text(json_object_array_get_idx(writes, a)), f_text(json_object_array_get_idx(other_writes, b))))
            plan_error(errors, "steps.writes", "write_conflict", "overlapping mutable targets require dependency ordering");
}
/* A command that only verifies leaves its worktree alone; any other step on a
 * head may change files there, whatever it declares. With parallelism 1 such
 * steps run one by one in the listed order. */
static bool changes_worktree(json_object *step) {
    const char *role = f_string(step, "role");
    return !role || strcmp(role, "verify") || f_string(f_field(step, "args"), "profile");
}
static bool worktree_race(json_object *a, json_object *b, json_object *errors) {
    const char *head = f_string(f_field(a, "args"), "head"), *other = f_string(f_field(b, "args"), "head");
    char message[512];
    if (!head || !other || strcmp(head, other) || (!changes_worktree(a) && !changes_worktree(b))) return false;
    (void)snprintf(message, sizeof(message), "steps %.64s and %.64s can run at the same time in the worktree of %.64s; make one need the other, or give them separate heads",
                   f_string(a, "id"), f_string(b, "id"), head);
    plan_error(errors, "steps.needs", "write_conflict", message);
    return true;
}
/* The user answers for the state of one head, so no step may change it while
 * the question is open, not even one after another. */
static bool human_race(json_object *a, json_object *b, json_object *errors) {
    const char *head = f_string(f_field(a, "args"), "head"), *other = f_string(f_field(b, "args"), "head");
    char message[512];
    if ((!plan_human(a) && !plan_human(b)) || !head || !other || strcmp(head, other) || (!changes_worktree(a) && !changes_worktree(b))) return false;
    (void)snprintf(message, sizeof(message), "one of the steps %.64s and %.64s asks the user about %.64s while the other may change it; make one need the other",
                   f_string(a, "id"), f_string(b, "id"), head);
    plan_error(errors, "steps.needs", "write_conflict", message);
    return true;
}
/* An inline prompt becomes a generated input during compilation. */
static void profile_handoff(json_object *plan, json_object *s, json_object *errors) {
    json_object *args = f_field(s, "args"), *decl = plan_output(plan, f_string(s, "id"), f_string(args, "result_file"));
    json_object *inputs = f_field(f_field(f_field(f_field(plan, "data"), "steps"), f_string(s, "id")), "inputs");
    bool prompt = f_field(args, "prompt") || f_field(inputs, f_string(args, "prompt_input"));
    if (!prompt || !f_string(decl, "path") || strcmp(f_string(decl, "path"), f_string(args, "result_file")))
        plan_error(errors, "steps.args.profile", "invalid_profile_handoff", "an agent step needs an inline prompt or a prompt_input naming a declared step input; result_file must name a declared output with the same path");
}
/* A merge step takes each merged step's commit as the input named after it, so
 * the run binds exactly the commits it merges. */
static void merge_sources(json_object *plan, json_object *step, json_object *errors) {
    json_object *args = f_field(step, "args"), *merge = f_field(args, "merge"), *steps = f_field(plan, "steps"), *inputs;
    const char *head = f_string(args, "head"), *role = f_string(step, "role");
    if (!merge) return;
    inputs = f_field(f_field(f_field(f_field(plan, "data"), "steps"), f_string(step, "id")), "inputs");
    if (!strcmp(role, "verify") || !plan_output(plan, f_string(step, "id"), "commit"))
        plan_error(errors, "steps.args.merge", "invalid_merge", "a merge step has the role work or compose and declares a commit output");
    for (size_t i = 0; i < json_object_array_length(merge); i++) {
        const char *id = f_text(json_object_array_get_idx(merge, i));
        json_object *source = plan_find(steps, id), *input = f_field(inputs, id);
        const char *from = f_string(f_field(source, "args"), "head"), *producer = f_string(input, "step"), *output = f_string(input, "output");
        if (!plan_commits(source) || !from || !strcmp(from, head) || !plan_spawns(steps, from) ||
            !producer || strcmp(producer, id) || !output || strcmp(output, "commit"))
            plan_error(errors, "steps.args.merge", "invalid_merge", "merge names agent or merge steps on other heads the plan creates, each with an input of the same name that takes its commit output");
    }
}
/* What two steps that may run in either order would do to each other. */
static void unordered(json_object *a, json_object *b, bool parallel, json_object *errors) {
    if (human_race(a, b, errors) || (parallel && worktree_race(a, b, errors))) return;
    write_conflicts(f_field(a, "writes"), f_field(b, "writes"), errors);
}
int plan_graph(json_object *plan, json_object *errors) {
    bool reach[PLAN_STEPS][PLAN_STEPS] = {{false}}, parallel = json_object_get_int64(f_field(f_field(plan, "envelope"), "parallelism")) > 1;
    json_object *steps = f_field(plan, "steps"); size_t n = json_object_array_length(steps), i, j;
    plan_reachability(steps, reach, errors);
    for (i = 0; i < n; i++) {
        json_object *s = json_object_array_get_idx(steps, i);
        const char *head = f_string(f_field(s, "args"), "head"); unsigned producers = 0;
        if (f_string(f_field(s, "args"), "profile")) profile_handoff(plan, s, errors);
        merge_sources(plan, s, errors);
        if (reach[i][i]) plan_error(errors, "steps.needs", "cycle", "dependency graph contains a cycle");
        for (j = 0; j < n; j++) {
            json_object *t = json_object_array_get_idx(steps, j); const char *branch = f_string(f_field(t, "args"), "branch");
            if (head && branch && !strcmp(head, branch)) {
                producers++; if (!reach[i][j]) plan_error(errors, "steps.args.head", "missing_head_dependency", "exec must depend on its head's spawn step");
            }
            if (j <= i) continue;
            if (branch && f_string(f_field(s, "args"), "branch") && !strcmp(branch, f_string(f_field(s, "args"), "branch")))
                plan_error(errors, "steps.args.branch", "duplicate_head", "each head has exactly one spawn recipe");
            if (reach[i][j] || reach[j][i]) continue;
            unordered(s, t, parallel, errors);
        }
        if (head && producers != 1) plan_error(errors, "steps.args.head", "unbound_head", "initial plans create every execution head from the bound source");
    }
    coverage(plan, errors);
    plan_review_graph(plan, reach, errors);
    plan_rounds_graph(plan, reach, errors);
    plan_push_graph(plan, reach, errors);
    plan_obligations_graph(plan, reach, errors);
    plan_evidence_graph(plan, reach, errors);
    return json_object_array_length(errors) ? -1 : 0;
}
