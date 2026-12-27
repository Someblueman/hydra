#include "fleet/away/away.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_push.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <string.h>

/* The plan that runs here while another computer does the work: a worker head,
 * the away step that leaves the returned commit on it, and a check that this
 * commit is the one the host's checks passed on. */

#define AWAY_STEP "elsewhere"
#define AWAY_CHECK "checked-elsewhere"
/* A plan on another computer can wait for the user there, and its own limits
 * end it, so this side only has to outlast it. */
#define AWAY_SECONDS (86400 - AWAY_CHECK_SECONDS)
#define AWAY_CHECK_SECONDS 60

size_t away_length(json_object *array) { return json_object_is_type(array, json_type_array) ? json_object_array_length(array) : 0; }
const char *away_host(json_object *plan) {
    const char *host = f_string(plan, "host");
    return host && *host ? host : NULL;
}
bool away_host_name(const char *text) { return f_name(text) && strlen(text) < 128; }

const char *away_bound(json_object *plan) {
    json_object *steps = f_field(plan, "steps");
    if (!f_number_is(plan, "schema_version", 1) || !plan_result_head(plan)) return "only a plan whose result is one branch can run on another computer";
    for (size_t i = 0; i < away_length(steps); i++)
        if (plan_push_step(json_object_array_get_idx(steps, i))) return "a plan that pushes runs on this computer, whose GitHub access it was approved for";
    return NULL;
}

/* plan-host <compiled>: the host the plan names, or - */
json_object *away_wish_cli(int argc, char **argv) {
    json_object *compiled = argc == 2 ? plan_read(argv[1]) : NULL;
    const char *host = away_host(f_field(compiled, "plan"));
    if (!compiled) return plan_failure("workflow plan", "invalid_arguments", "use plan-host <compiled.json>", "run hydra plan --help");
    puts(host ? host : "-");
    json_object_put(compiled);
    return NULL;
}

static json_object *list(const char *first, const char *second) {
    json_object *array = json_object_new_array();
    if (first) json_object_array_add(array, json_object_new_string(first));
    if (second) json_object_array_add(array, json_object_new_string(second));
    return array;
}
static json_object *step(const char *id, const char *role, const char *kind, json_object *needs, json_object *writes, json_object *args) {
    json_object *out = json_object_new_object();
    f_string_add(out, "id", id); f_string_add(out, "role", role); f_string_add(out, "kind", kind);
    json_object_object_add(out, "needs", needs); json_object_object_add(out, "writes", writes); json_object_object_add(out, "args", args);
    return out;
}
static json_object *steps(const char *worker, const char *writes, const char *host, const char *digest) {
    json_object *out = json_object_new_array(), *args = json_object_new_object(), *argv = list("git", "merge-base");
    char ref[128];
    f_string_add(args, "branch", worker); f_string_add(args, "terminal_mode", "headless");
    json_object_array_add(out, step("spawn-worker", "work", "spawn", json_object_new_array(), json_object_new_array(), args));
    args = json_object_new_object();
    f_string_add(args, "head", worker); f_string_add(args, "away", host); f_string_add(args, "plan", digest); f_int_add(args, "timeout", AWAY_SECONDS);
    json_object_array_add(out, step(AWAY_STEP, "compose", "exec", list("spawn-worker", NULL), list(writes, NULL), args));
    args = json_object_new_object();
    (void)f_format(ref, sizeof(ref), AWAY_REFS "%s", digest);
    json_object_array_add(argv, json_object_new_string("--is-ancestor")); json_object_array_add(argv, json_object_new_string("HEAD")); json_object_array_add(argv, json_object_new_string(ref));
    f_string_add(args, "head", worker); json_object_object_add(args, "argv", argv); f_int_add(args, "timeout", AWAY_CHECK_SECONDS);
    json_object_array_add(out, step(AWAY_CHECK, "verify", "exec", list("spawn-worker", AWAY_STEP), json_object_new_array(), args));
    return out;
}
/* Everything the plan promises is checked there. */
static json_object *requirements(json_object *plan) {
    json_object *from = f_field(plan, "requirements"), *out = json_object_new_array();
    for (size_t i = 0; i < away_length(from); i++) {
        json_object *source = json_object_array_get_idx(from, i), *row = json_object_new_object();
        f_string_add(row, "id", f_string(source, "id")); f_string_add(row, "criterion", f_string(source, "criterion"));
        f_string_add(row, "deliverable", AWAY_STEP); f_string_add(row, "check", AWAY_CHECK);
        json_object_array_add(out, row);
    }
    return out;
}
static json_object *deliverables(const char *host) {
    json_object *row = json_object_new_object(), *out = json_object_new_array();
    char text[256];
    (void)f_format(text, sizeof(text), "The commit that the plan left on %s", host);
    f_string_add(row, "id", AWAY_STEP); f_string_add(row, "description", text); f_string_add(row, "step", AWAY_STEP);
    f_string_add(row, "output", "commit"); f_string_add(row, "destination", "run-artifact");
    json_object_array_add(out, row);
    return out;
}
static json_object *checks(const char *host) {
    json_object *row = json_object_new_object(), *out = json_object_new_array();
    char text[256];
    (void)f_format(text, sizeof(text), "The plan's own checks passed on %s, on the commit the worker has here", host);
    f_string_add(row, "id", AWAY_CHECK); f_string_add(row, "method", "command"); f_string_add(row, "definition", text);
    f_string_add(row, "step", AWAY_CHECK); f_string_add(row, "input", "subject"); f_string_add(row, "report", "report"); f_string_add(row, "deliverable", AWAY_STEP);
    json_object_array_add(out, row);
    return out;
}
static json_object *data(void) {
    return f_parse("{\"schema_version\":1,\"inputs\":{},\"steps\":{"
        "\"" AWAY_STEP "\":{\"outputs\":{\"commit\":{\"type\":\"file\",\"path\":\"commit\",\"max_bytes\":128}}},"
        "\"" AWAY_CHECK "\":{\"inputs\":{\"subject\":{\"step\":\"" AWAY_STEP "\",\"output\":\"commit\"}},"
        "\"outputs\":{\"report\":{\"type\":\"object\",\"path\":\"report.json\",\"max_bytes\":4096}}}}}");
}
static json_object *envelope(json_object *plan, const char *writes) {
    json_object *out = json_object_new_object();
    json_object_object_add(out, "hosts", list("local", NULL)); json_object_object_add(out, "tools", list("git", NULL));
    json_object_object_add(out, "effects", list("execute", "worktree")); json_object_object_add(out, "writes", list(writes, NULL));
    f_int_add(out, "parallelism", 1); f_int_add(out, "timeout_seconds", AWAY_SECONDS + AWAY_CHECK_SECONDS);
    f_int_add(out, "artifact_bytes", 1048576); f_int_add(out, "max_heads", 1);
    json_object_object_add(out, "disk_mb", json_object_get(f_field(f_field(plan, "envelope"), "disk_mb")));
    f_int_add(out, "retry_budget", 0); f_int_add(out, "repair_budget", 0);
    return out;
}
static json_object *local_plan(json_object *plan, const char *host, const char *digest) {
    json_object *out = json_object_new_object();
    const char *worker = plan_result_head(plan);
    char writes[80];
    (void)f_format(writes, sizeof(writes), "%s:*", worker);
    f_int_add(out, "schema_version", 1); f_string_add(out, "id", f_string(plan, "id")); f_string_add(out, "objective", f_string(plan, "objective"));
    json_object_object_add(out, "context", json_object_new_array()); json_object_object_add(out, "assumptions", json_object_new_array()); json_object_object_add(out, "questions", json_object_new_array());
    json_object_object_add(out, "deliverables", deliverables(host)); json_object_object_add(out, "requirements", requirements(plan));
    json_object_object_add(out, "checks", checks(host)); json_object_object_add(out, "steps", steps(worker, writes, host, digest));
    json_object_object_add(out, "data", data()); json_object_object_add(out, "envelope", envelope(plan, writes));
    return out;
}

static json_object *compile(json_object *plan, json_object *policy, json_object *assets, const char *root, const char *output) {
    json_object *errors = json_object_new_array(), *compiled = plan_compile(plan, policy, root, assets, errors), *result;
    char digest[65];
    if (compiled && !away_length(errors) && !plan_write_canonical(compiled, output, digest)) { puts(digest); result = NULL; }
    else {
        json_object *first = json_object_array_get_idx(errors, 0);
        result = plan_failure("workflow plan", f_string(first, "code") ? f_string(first, "code") : "compile_failed",
                              f_string(first, "message") ? f_string(first, "message") : "the plan could not be compiled for this checkout",
                              f_string(first, "recovery") ? f_string(first, "recovery") : "publish the plan again");
    }
    json_object_put(errors); json_object_put(compiled);
    return result;
}

/* away-plan <compiled> <host> <root> <output>: compiles the run that follows
 * the plan from here and prints its digest. */
json_object *away_plan_cli(int argc, char **argv) {
    json_object *compiled = argc == 5 ? plan_read(argv[1]) : NULL, *plan = f_field(compiled, "plan"), *local, *policy, *result;
    char digest[65];
    if (!compiled || !away_host_name(argv[2]) || away_bound(plan) || plan_digest(compiled, digest)) {
        json_object_put(compiled);
        return plan_failure("workflow plan", "not_movable", "this plan cannot run on another computer", "leave host out of the plan");
    }
    local = local_plan(plan, argv[2], digest); policy = json_object_new_object();
    f_int_add(policy, "schema_version", 1); json_object_object_add(policy, "envelope", json_object_get(f_field(local, "envelope")));
    result = compile(local, policy, NULL, argv[3], argv[4]);
    json_object_put(local); json_object_put(policy); json_object_put(compiled);
    return result;
}

/* away-rebind <compiled> <root> <output>: the same plan, compiled for the
 * checkout at root on this host, which has to be at the plan's commit. */
json_object *away_rebind_cli(int argc, char **argv) {
    json_object *compiled = argc == 4 ? plan_read(argv[1]) : NULL, *result;
    if (!compiled) return plan_failure("workflow plan", "invalid_arguments", "use away-rebind <compiled.json> <root> <output>", "send the plan again");
    result = compile(f_field(compiled, "plan"), f_field(compiled, "policy"), f_field(compiled, "assets"), argv[2], argv[3]);
    json_object_put(compiled);
    return result;
}
