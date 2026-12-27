#include "fleet/support/json.h"
#include "fleet/away/away.h"
#include "fleet/plan/plan_expansion.h"
#include "fleet/task/task.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_push.h"
#include "fleet/plan/plan_rounds.h"
#include <stdio.h>
#include <string.h>

bool plan_integer(json_object *o, const char *key, int64_t lo, int64_t hi) {
    json_object *v = f_field(o, key); int64_t n = json_object_get_int64(v);
    return json_object_is_type(v, json_type_int) && n >= lo && n <= hi;
}
static bool strings(json_object *array, size_t minimum, bool ids) {
    size_t i, j;
    if (!plan_list(array, minimum, 64)) return false;
    for (i = 0; i < json_object_array_length(array); i++) {
        const char *s = f_text(json_object_array_get_idx(array, i));
        if (!plan_text(json_object_array_get_idx(array, i)) || (ids && !plan_id(s))) return false;
        for (j = 0; j < i; j++) if (!strcmp(s, f_text(json_object_array_get_idx(array, j)))) return false;
    }
    return true;
}
/* The published YAML reader intentionally has no escaping syntax. Reject
 * strings outside its lossless subset instead of rewriting executable bytes. */
static bool yaml_text(const char *s) {
    const char *p;
    if (!s || !*s || strlen(s) > 4096 || s[0] == ' ' || s[strlen(s)-1] == ' ') return false;
    for (p = s; *p; p++) if ((unsigned char)*p < 32 || strchr("'\"{}[],#&*!|>", *p)) return false;
    return true;
}
static bool scope(const char *s) {
    const char *colon; char head[65]; size_t length;
    if (!s || !(colon = strchr(s, ':'))) return false;
    length = (size_t)(colon - s); if (!length || length >= sizeof(head)) return false;
    memcpy(head, s, length); head[length] = '\0';
    return plan_id(head) && (!strcmp(colon + 1, "*") || task_path(colon + 1));
}
bool plan_scope_permitted(json_object *allowed, const char *s) {
    size_t i;
    for (i = 0; i < json_object_array_length(allowed); i++) {
        const char *a = f_text(json_object_array_get_idx(allowed, i)); size_t n = strlen(a);
        if (!strcmp(a, s) || (n && a[n-1] == '*' && !strncmp(a, s, n-1))) return true;
        if (!strncmp(a, s, n) && s[n] == '/') return true;
    }
    return false;
}
/* Policy-only write scope: any head created by a spawn step of the plan being
 * validated. Plans still declare concrete <head>:<path> scopes. Admission
 * refuses spawn branches that already exist, so this never names the source
 * checkout or an existing head. */
#define PLAN_SPAWNED_SCOPE "@spawned:*"
bool plan_scope_spawned(json_object *steps, const char *s) {
    const char *colon = s ? strchr(s, ':') : NULL; char head[65];
    if (!colon || (size_t)(colon - s) >= sizeof(head) || !json_object_is_type(steps, json_type_array)) return false;
    memcpy(head, s, (size_t)(colon - s)); head[colon - s] = '\0';
    return plan_spawns(steps, head);
}
static bool policy_write(json_object *allowed, json_object *steps, const char *s) {
    return plan_scope_permitted(allowed, s) || (plan_has(allowed, PLAN_SPAWNED_SCOPE) && plan_scope_spawned(steps, s));
}
static bool write_scopes(json_object *writes, bool policy) {
    size_t i;
    for (i = 0; i < json_object_array_length(writes); i++) {
        const char *s = f_text(json_object_array_get_idx(writes, i));
        if (!scope(s) && !(policy && s && !strcmp(s, PLAN_SPAWNED_SCOPE))) return false;
    }
    return true;
}
static bool envelope(json_object *o, bool policy) {
    const char *const keys[] = {"hosts", "tools", "effects", "writes", "parallelism", "timeout_seconds", "artifact_bytes", "max_heads", "disk_mb", "retry_budget", "repair_budget", NULL};
    if (!task_keys(o, keys) || !strings(f_field(o, "hosts"), 1, false) || !strings(f_field(o, "tools"), 1, false) ||
        !strings(f_field(o, "effects"), 1, true) || !strings(f_field(o, "writes"), 0, false) ||
        !plan_integer(o, "parallelism", 1, 16) || !plan_integer(o, "timeout_seconds", 1, 86400) ||
        !plan_integer(o, "artifact_bytes", 1, 64 * TASK_FILE_LIMIT) || !plan_integer(o, "max_heads", 1, 64) ||
        !plan_integer(o, "disk_mb", 1, 1048576) || !f_number_is(o, "retry_budget", 0) || !plan_integer(o, "repair_budget", 0, 10)) return false;
    return write_scopes(f_field(o, "writes"), policy);
}
/* An agent step names its prompt either as a declared input or inline; the
 * compiler lowers an inline prompt to a generated, digest-bound input. */
static bool inline_prompt(json_object *value) {
    const char *text = f_text(value);
    return json_object_is_type(value, json_type_string) && text && *text &&
        strlen(text) == (size_t)json_object_get_string_len(value) && strlen(text) <= PLAN_PROMPT_LIMIT;
}
static bool agent_recipe(json_object *args) {
    json_object *prompt = f_field(args, "prompt");
    if (!plan_id(f_string(args, "profile")) || !plan_id(f_string(args, "result_file"))) return false;
    if (prompt) return !f_field(args, "prompt_input") && inline_prompt(prompt);
    return plan_id(f_string(args, "prompt_input"));
}
static bool argv_recipe(json_object *args) {
    return plan_list(f_field(args, "argv"), 1, 64) && !f_field(args, "profile") && !f_field(args, "prompt_input") &&
        !f_field(args, "prompt") && !f_field(args, "result_file") && !f_field(args, "review");
}
/* A merge step is Hydra's own: it merges the commits other steps left on their
 * branches into its head, in the listed order. */
static bool merge_recipe(json_object *args) {
    const char *const keys[] = {"head", "merge", "timeout", NULL};
    return task_keys(args, keys) && strings(f_field(args, "merge"), 1, true);
}
/* The step of a run that follows a plan on another computer. Hydra writes it
 * itself, when a plan that names a host is started. */
static bool away_recipe(json_object *args, json_object *env, json_object *errors, const char *path) {
    const char *const keys[] = {"head", "away", "plan", "timeout", NULL};
    const char *code = NULL;
    if (!task_keys(args, keys) || !plan_id(f_string(args, "head")) || !plan_integer(args, "timeout", 1, 86400) ||
        !away_host_name(f_string(args, "away")) || !task_hex(f_string(args, "plan"), 64)) code = "invalid_step";
    else if (!plan_has(f_field(env, "effects"), "execute")) code = "unauthorized";
    if (code) plan_error(errors, path, code, "a step on another computer names head, away, plan and timeout, and needs the effect execute");
    return !code;
}
bool plan_question(json_object *value) {
    const char *text = f_text(value);
    if (!json_object_is_type(value, json_type_string) || !text || strlen(text) > PLAN_QUESTION_LIMIT ||
        strlen(text) != (size_t)json_object_get_string_len(value) || !text[strspn(text, " ")]) return false;
    for (; *text; text++) if ((unsigned char)*text < 32 || *text == 127) return false;
    return true;
}
/* A human step changes nothing: it asks about the head it names, or only when
 * the review it names does not approve or a protected path changed. */
static bool human_subject(json_object *args) {
    const char *const question[] = {"head", "question", NULL}, *const review[] = {"head", "review", NULL}, *const protect[] = {"head", "protect", NULL}, *const checks[] = {"head", "checks", NULL};
    if (f_field(args, "review")) return task_keys(args, review) && plan_id(f_string(args, "review"));
    if (f_field(args, "protect")) return task_keys(args, protect) && plan_protect_paths(f_field(args, "protect"));
    if (f_field(args, "checks")) return task_keys(args, checks) && plan_id(f_string(args, "checks"));
    return task_keys(args, question) && plan_question(f_field(args, "question"));
}
static bool human_recipe(json_object *args, const char *role, json_object *writes, json_object *errors, const char *path) {
    if (human_subject(args) && plan_id(f_string(args, "head")) && !strcmp(role, "verify") && !json_object_array_length(writes)) return true;
    plan_error(errors, path, "invalid_step", "an approval-wait step has the role verify, no writes, and only head and one of question (one line, at most 1000 bytes), review (the review step it judges), checks (the step that waits for them) or protect (1 to 32 paths)");
    return false;
}
static bool yaml_argv(json_object *argv) {
    for (size_t i = 0; i < json_object_array_length(argv); i++) if (!yaml_text(f_text(json_object_array_get_idx(argv, i)))) return false;
    return true;
}
static bool exec_recipe(json_object *args, json_object *env, json_object *errors, const char *path) {
    const char *const exec_keys[] = {"head", "argv", "profile", "prompt_input", "prompt", "result_file", "merge", "review", "fixes", "repeats", "timeout", NULL};
    json_object *argv = f_field(args, "argv");
    char tool[128];
    if (!task_keys(args, exec_keys) || !plan_id(f_string(args, "head")) || !plan_integer(args, "timeout", 1, 86400)) goto invalid;
    if (f_field(args, "merge")) {
        if (!merge_recipe(args)) goto invalid;
        if (!plan_has(f_field(env, "effects"), "worktree")) goto unauthorized;
    } else if (argv) {
        if (!argv_recipe(args)) goto invalid;
        if (!yaml_argv(argv)) {
            plan_error(errors, path, "unsupported_argument", "argv must fit workflow schema 1 scalar syntax; put complex code in a repository script or a proposal asset passed as @input/<name>"); return false;
        }
        if (!plan_has(f_field(env, "tools"), f_text(json_object_array_get_idx(argv, 0)))) goto unauthorized;
    } else {
        if (!agent_recipe(args)) {
            plan_error(errors, path, "invalid_step", "an agent step needs profile, result_file and exactly one of prompt (inline text, 1 byte to 32 KiB, no NUL) or prompt_input"); return false;
        }
        snprintf(tool, sizeof(tool), "profile:%s", f_string(args, "profile"));
        if (!plan_has(f_field(env, "tools"), tool)) goto unauthorized;
    }
    if (!plan_has(f_field(env, "effects"), "execute")) goto unauthorized;
    return true;
invalid:
    plan_error(errors, path, "invalid_step", "invalid fields, recipe, dependency list, role or write scope"); return false;
unauthorized:
    plan_error(errors, path, "unauthorized", "operation, tool or write scope is outside the declared envelope"); return false;
}
static bool run_recipe(json_object *args, json_object *env, json_object *errors, const char *path) {
    return f_field(args, "away") ? away_recipe(args, env, errors, path) : exec_recipe(args, env, errors, path);
}
static bool step_fields(json_object *step) {
    const char *const keys[] = {"id", "role", "kind", "needs", "args", "writes", NULL};
    const char *role = f_string(step, "role");
    return task_keys(step, keys) && plan_id(f_string(step, "id")) && role &&
        (!strcmp(role, "work") || !strcmp(role, "compose") || !strcmp(role, "verify")) &&
        strings(f_field(step, "needs"), 0, true) && strings(f_field(step, "writes"), 0, false);
}
static bool supported_version(json_object *plan) {
    return f_number_is(plan, "schema_version", 1) || f_number_is(plan, "schema_version", 2);
}
static bool placed_hosts(json_object *plan, json_object *env) {
    return f_number_is(plan, "schema_version", 2) ||
        (json_object_array_length(f_field(env, "hosts")) == 1 && plan_has(f_field(env, "hosts"), "local"));
}
static bool supported_kind(const char *kind, bool distributed) {
    return kind && (distributed ? !strcmp(kind, "task") : (!strcmp(kind, "exec") || !strcmp(kind, "spawn") || !strcmp(kind, PLAN_HUMAN_KIND)));
}
static bool task_recipe(json_object *step) {
    const char *const keys[] = {"task_input", "source_step", NULL};
    json_object *args = f_field(step, "args"); const char *producer = f_string(args, "source_step");
    if (!task_keys(args, keys) || !plan_id(f_string(args, "task_input"))) return false;
    return !f_field(args, "source_step") || (plan_id(producer) && strcmp(f_string(step, "role"), "verify") &&
        plan_has(f_field(step, "needs"), producer));
}
static bool spawn_recipe(json_object *args, const char *role, json_object *writes) {
    const char *const keys[] = {"branch", "terminal_mode", NULL};
    const char *terminal = f_string(args, "terminal_mode"); json_object *value;
    if (!task_keys(args, keys) || !plan_id(f_string(args, "branch")) || strcmp(role, "work") || json_object_array_length(writes)) return false;
    return !json_object_object_get_ex(args, "terminal_mode", &value) || (terminal && (!strcmp(terminal, "interactive") || !strcmp(terminal, "headless")));
}
static bool review_recipe(json_object *args, const char *role, json_object *writes, json_object *errors, const char *path) {
    if (!f_field(args, "review") || (plan_id(f_string(args, "review")) && !strcmp(role, "verify") && !json_object_array_length(writes))) return true;
    plan_error(errors, path, "invalid_step", "a review names the step whose commit it looks at, and has the role verify and no writes");
    return false;
}
/* A step that runs here on a head: a question for the user or an exec step. */
static bool local_recipe(json_object *step, json_object *env, json_object *errors, const char *path) {
    json_object *args = f_field(step, "args"), *writes = f_field(step, "writes");
    const char *role = f_string(step, "role");
    if (plan_human(step)) return human_recipe(args, role, writes, errors, path);
    if (plan_push_step(step) || plan_checks_step(step)) {
        if (plan_push_recipe(args, role, writes) && plan_id(f_string(args, "head")) && plan_integer(args, "timeout", 1, 86400)) return true;
        plan_error(errors, path, "invalid_step", "a push has head, push (the branch on origin), timeout and optionally pull_request; checks has head, checks (the push step) and timeout; both have the role verify and no writes");
        return false;
    }
    if (!run_recipe(args, env, errors, path) || !review_recipe(args, role, writes, errors, path)) return false;
    if (plan_rounds_recipe(args)) return true;
    plan_error(errors, path, "invalid_step", "fixes names the review whose findings an agent step fixes, and repeats the step that a command or review does again");
    return false;
}
static bool recipe(json_object *step, json_object *env, json_object *errors, const char *path, bool distributed) {
    const char *kind = f_string(step, "kind"), *role = f_string(step, "role");
    json_object *args = f_field(step, "args"), *writes = f_field(step, "writes");
    size_t i;
    if (!step_fields(step)) goto invalid;
    if (!supported_kind(kind, distributed)) {
        plan_error(errors, path, "unsupported_operation", "schema 1 supports local spawn, exec and approval-wait; schema 2 supports explicitly placed task recipes"); return false;
    }
    if (distributed) {
        if (!task_recipe(step)) goto invalid;
    } else if (!strcmp(kind, "spawn")) {
        if (!spawn_recipe(args, role, writes)) goto invalid;
        if (!plan_has(f_field(env, "effects"), "worktree")) goto unauthorized;
    } else if (!local_recipe(step, env, errors, path)) return false;
    for (i = 0; i < json_object_array_length(writes); i++) {
        const char *s = f_text(json_object_array_get_idx(writes, i));
        if (!scope(s)) goto invalid;
        if (!plan_scope_permitted(f_field(env, "writes"), s)) goto unauthorized;
        if (!strcmp(kind, "exec")) {
            const char *head = f_string(args, "head"); size_t n = strlen(head);
            if (strncmp(head, s, n) || s[n] != ':') goto invalid;
        }
    }
    return true;
invalid:
    plan_error(errors, path, "invalid_step", "invalid fields, recipe, dependency list, role or write scope"); return false;
unauthorized:
    plan_error(errors, path, "unauthorized", "operation, tool or write scope is outside the declared envelope"); return false;
}
static bool records(json_object *array, const char *path, const char *const keys[], json_object *errors) {
    size_t i;
    if (!plan_list(array, 1, PLAN_REQUIREMENTS)) { plan_error(errors, path, "invalid_collection", "expected 1 to 64 records"); return false; }
    for (i = 0; i < json_object_array_length(array); i++) {
        json_object *row = json_object_array_get_idx(array, i); const char *id = f_string(row, "id");
        if (!task_keys(row, keys) || !plan_id(id) || plan_index(array, id) != (int)i) {
            plan_error(errors, path, "invalid_record", "unknown fields, invalid ID or duplicate ID"); return false;
        }
    }
    return true;
}
/* Names the value the policy lacks, and for a tool how the user can allow it. */
static void policy_excess(json_object *errors, const char *set, const char *value) {
    char message[512];
    if (!strcmp(set, "tools"))
        (void)snprintf(message, sizeof(message), "plan exceeds supplied policy: the tool %.64s is not allowed; use only allowed tools, "
                       "or ask the user to allow it with hydra plan policy --allow-tool %.64s", value, value);
    else (void)snprintf(message, sizeof(message), "plan exceeds supplied policy: %s %.200s is not allowed", set, value);
    plan_error(errors, set, "unauthorized", message);
}
static void policy_bounds(json_object *env, json_object *allowed, json_object *steps, json_object *errors) {
    size_t i, j;
    const char *sets[] = {"hosts", "tools", "effects", "writes"};
    const char *bounds[] = {"parallelism", "timeout_seconds", "artifact_bytes", "max_heads", "repair_budget"};
    for (i = 0; i < 4; i++) {
        json_object *set = f_field(env, sets[i]);
        for (j = 0; j < json_object_array_length(set); j++) {
            const char *s = f_text(json_object_array_get_idx(set, j));
            if (!(i == 3 ? policy_write(f_field(allowed, sets[i]), steps, s) : plan_has(f_field(allowed, sets[i]), s)))
                policy_excess(errors, sets[i], s);
            if (i == 2 && strcmp(s, "worktree") && strcmp(s, "execute")) plan_error(errors, "effects", "unsupported_effect", "supported effects are worktree and execute");
        }
    }
    for (i = 0; i < 5; i++) if (json_object_get_int64(f_field(env, bounds[i])) > json_object_get_int64(f_field(allowed, bounds[i])))
        plan_error(errors, bounds[i], "over_budget", "plan budget exceeds policy; use shorter timeouts or fewer rounds of a review, or the user can see and change the limits with hydra plan policy");
    if (json_object_get_int64(f_field(env, "disk_mb")) < json_object_get_int64(f_field(allowed, "disk_mb")))
        plan_error(errors, "disk_mb", "unauthorized", "plan free-space floor is below policy");
}
static void repair_version(json_object *plan, json_object *errors) {
    if (f_number_is(plan, "schema_version", 1) && !f_number_is(f_field(plan, "envelope"), "repair_budget", 0))
        plan_error(errors, "envelope.repair_budget", "unsupported_repair", "repairs require plan schema 2");
}
/* The gates the user requires of every plan. */
static bool policy_gates(json_object *policy) {
    return (!f_field(policy, "agent") || plan_id(f_string(policy, "agent"))) && (!f_field(policy, "review") || plan_id(f_string(policy, "review"))) &&
        (!f_field(policy, "rounds") || plan_rounds_number(f_field(policy, "rounds"))) &&
        (!f_field(policy, "push") || plan_push_branch(f_string(policy, "push"), true)) &&
        (!f_field(policy, "protected") || plan_protect_paths(f_field(policy, "protected")));
}
static void check_host(json_object *plan, json_object *errors) {
    const char *bound;
    if (!f_field(plan, "host")) return;
    if (!away_host_name(f_string(plan, "host"))) {
        plan_error(errors, "host", "invalid_host", "host is the name of a registered computer (hydra plan hosts lists them), or any for whichever is free");
        return;
    }
    bound = away_bound(plan);
    if (bound) plan_error(errors, "host", "not_movable", bound);
}
int plan_validate(json_object *plan, json_object *policy, json_object *errors) {
    const char *const keys[] = {"schema_version", "id", "objective", "context", "assumptions", "questions", "deliverables", "requirements", "checks", "obligations", "steps", "data", "envelope", "relations", "reuse_policy", "host", NULL};
    const char *const policy_keys[] = {"schema_version", "envelope", "expansion", "agent", "review", "rounds", "protected", "push", NULL};
    const char *const deliverable_keys[] = {"id", "description", "step", "output", "destination", NULL};
    const char *const requirement_keys[] = {"id", "criterion", "deliverable", "check", NULL};
    const char *const check_keys[] = {"id", "method", "definition", "step", "input", "report", "deliverable", NULL};
    json_object *env = f_field(plan, "envelope"), *allowed = f_field(policy, "envelope"), *steps = f_field(plan, "steps");
    bool distributed = f_number_is(plan, "schema_version", 2);
    size_t i; int64_t seconds = 0; unsigned heads = 0; char path[128];
    if (!task_keys(plan, keys) || !supported_version(plan) || !plan_id(f_string(plan, "id")) ||
        !plan_text(f_field(plan, "objective")) || !strings(f_field(plan, "context"), 0, false) ||
        !strings(f_field(plan, "assumptions"), 0, false) || !strings(f_field(plan, "questions"), 0, false))
        plan_error(errors, "$", "invalid_plan", "expected schema 1 or 2, objective, ID and explicit context, assumptions and questions arrays; unknown fields are rejected");
    check_host(plan, errors);
    if (plan_list(f_field(plan, "questions"), 1, 64)) plan_error(errors, "questions", "unresolved_question", "resolve material questions before compilation");
    if (!envelope(env, false) || !task_keys(policy, policy_keys) || !f_number_is(policy, "schema_version", 1) || !envelope(allowed, true) ||
        !policy_gates(policy) || !plan_expansion_policy(policy, errors)) {
        plan_error(errors, "envelope", "invalid_policy", "explicit bounded plan and policy envelopes required; execution retries must be zero, repairs bounded to 0 through 10 and expansion bounds, when declared, complete"); return -1;
    }
    if (!placed_hosts(plan, env))
        plan_error(errors, "envelope.hosts", "unsupported_host", "only local execution is implemented");
    repair_version(plan, errors);
    policy_bounds(env, allowed, steps, errors);
    if (!plan_list(steps, 1, PLAN_STEPS)) plan_error(errors, "steps", "invalid_steps", "expected 1 to 64 steps");
    else for (i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        snprintf(path, sizeof(path), "steps[%zu]", i);
        if (!recipe(step, env, errors, path, distributed)) continue;
        if (plan_index(steps, f_string(step, "id")) != (int)i) plan_error(errors, path, "duplicate_id", "step ID is repeated");
        if (!strcmp(f_string(step, "kind"), "spawn")) heads++;
        else seconds += json_object_get_int64(f_field(f_field(step, "args"), "timeout"));
    }
    if (seconds > json_object_get_int64(f_field(env, "timeout_seconds")) || heads > json_object_get_int64(f_field(env, "max_heads")))
        plan_error(errors, "envelope", "over_budget", "sum of execution timeouts or created heads exceeds plan budget");
    (void)records(f_field(plan, "deliverables"), "deliverables", deliverable_keys, errors);
    (void)records(f_field(plan, "requirements"), "requirements", requirement_keys, errors);
    (void)records(f_field(plan, "checks"), "checks", check_keys, errors);
    if (json_object_array_length(errors)) return -1;
    (void)plan_reuse_validate(plan, errors);
    (void)plan_obligations_validate(plan, errors);
    if (json_object_array_length(errors)) return -1;
    (void)plan_relations(plan, errors);
    plan_review_required(plan, policy, errors);
    plan_protect_required(plan, policy, errors);
    plan_push_allowed(plan, policy, errors);
    return plan_graph(plan, errors);
}
