#define _XOPEN_SOURCE 700
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_push.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/support/sha256.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *f_home, *f_hydra;
static json_object *fixture(void) { return plan_read("tests/fixtures/plan/plan.json"); }
static void expect(json_object *plan, json_object *policy, const char *code) {
    json_object *errors = json_object_new_array(); size_t i; bool found = false;
    int status = plan_validate(plan, policy, errors);
    if (!code) assert(status == 0 && json_object_array_length(errors) == 0);
    else {
        assert(status != 0);
        for (i = 0; i < json_object_array_length(errors); i++) if (!strcmp(f_string(json_object_array_get_idx(errors, i), "code"), code)) found = true;
        if (!found) fprintf(stderr, "%s\n", json_object_to_json_string(errors));
        assert(found);
    }
    json_object_put(errors);
}
static void terminal_cases(void) {
    json_object *plan = fixture(), *policy = plan_read("tests/fixtures/plan/policy.json");
    json_object *args = f_field(json_object_array_get_idx(f_field(plan, "steps"), 0), "args");
    f_string_add(args, "terminal_mode", "headless"); expect(plan, policy, NULL);
    f_string_add(args, "terminal_mode", "interactive"); expect(plan, policy, NULL);
    f_string_add(args, "terminal_mode", "auto"); expect(plan, policy, "invalid_step");
    json_object_object_add(args, "terminal_mode", json_object_new_boolean(true)); expect(plan, policy, "invalid_step");
    json_object_object_add(args, "terminal_mode", NULL); expect(plan, policy, "invalid_step");
    json_object_object_del(args, "terminal_mode"); expect(plan, policy, NULL);
    json_object_put(plan); json_object_put(policy);
}
/* Two steps share a head's worktree: with parallelism above 1 they need an
 * order whatever they declare, unless both only verify. */
static void worktree_race_cases(void) {
    json_object *plan = plan_read("tests/fixtures/plan/plan.json"), *policy = plan_read("tests/fixtures/plan/policy.json");
    json_object *extra = f_parse("{\"id\":\"beside\",\"role\":\"work\",\"kind\":\"exec\",\"needs\":[\"spawn\"],\"writes\":[],"
                                 "\"args\":{\"head\":\"plan-smoke\",\"argv\":[\"sh\",\"x.sh\"],\"timeout\":5}}");
    assert(plan && policy && extra);
    json_object_array_add(f_field(plan, "steps"), extra);
    expect(plan, policy, NULL);
    f_int_add(f_field(plan, "envelope"), "parallelism", 2); f_int_add(f_field(policy, "envelope"), "parallelism", 2);
    expect(plan, policy, "write_conflict");
    json_object_object_add(extra, "needs", f_parse_value("[\"spawn\",\"verify\"]"));
    expect(plan, policy, NULL);
    f_string_add(extra, "role", "verify"); json_object_object_add(extra, "needs", f_parse_value("[\"spawn\",\"compose\"]"));
    expect(plan, policy, NULL);
    json_object_put(plan); json_object_put(policy);
}
static void graph_cases(void) {
    json_object *plan = fixture(), *policy = plan_read("tests/fixtures/plan/policy.json"), *steps, *compose, *worker;
    assert(plan && policy); expect(plan, policy, NULL);
    json_object_object_add(f_field(policy, "envelope"), "disk_mb", json_object_new_int(2));
    expect(plan, policy, "unauthorized");
    json_object_object_add(f_field(plan, "envelope"), "disk_mb", json_object_new_int(3));
    expect(plan, policy, NULL);
    json_object_object_add(f_field(policy, "envelope"), "disk_mb", json_object_new_int(1));
    steps = f_field(plan, "steps");
    json_object_object_add(json_object_array_get_idx(steps, 0), "needs", f_parse_value("[\"verify\"]"));
    expect(plan, policy, "cycle"); json_object_put(plan); plan = fixture(); steps = f_field(plan, "steps");
    compose = json_object_array_get_idx(steps, 1); worker = plan_canonical(compose);
    f_string_add(worker, "id", "parallel"); f_string_add(worker, "role", "work");
    json_object_object_add(compose, "writes", f_parse_value("[\"plan-smoke:shared\"]"));
    json_object_object_add(worker, "writes", f_parse_value("[\"plan-smoke:shared/subdir\"]"));
    json_object_object_add(f_field(plan, "envelope"), "writes", f_parse_value("[\"plan-smoke:*\"]"));
    json_object_object_add(f_field(policy, "envelope"), "writes", f_parse_value("[\"plan-smoke:*\"]"));
    json_object_array_add(steps, worker); expect(plan, policy, "write_conflict");
    worktree_race_cases();
    json_object_object_add(compose, "needs", f_parse_value("[\"spawn\",\"parallel\"]")); expect(plan, policy, NULL);
    json_object_object_add(f_field(policy, "envelope"), "writes", f_parse_value("[\"other-head:*\"]")); expect(plan, policy, "unauthorized");
    json_object_put(plan); json_object_put(policy);
}
/* @spawned:* is a policy-only scope for heads created by the plan's own spawn steps. */
static void spawned_scope_cases(void) {
    json_object *plan = fixture(), *policy = plan_read("tests/fixtures/plan/policy.json"), *env, *allowed;
    assert(plan && policy); env = f_field(plan, "envelope"); allowed = f_field(policy, "envelope");
    json_object_object_add(json_object_array_get_idx(f_field(plan, "steps"), 1), "writes", f_parse_value("[\"plan-smoke:report.txt\"]"));
    json_object_object_add(env, "writes", f_parse_value("[\"plan-smoke:*\"]"));
    expect(plan, policy, "unauthorized");
    json_object_object_add(allowed, "writes", f_parse_value("[\"@spawned:*\"]"));
    expect(plan, policy, NULL);
    json_object_object_add(env, "writes", f_parse_value("[\"plan-smoke:*\",\"existing-head:*\"]"));
    expect(plan, policy, "unauthorized");
    json_object_object_add(env, "writes", f_parse_value("[\"@spawned:*\"]"));
    expect(plan, policy, "invalid_policy");
    json_object_object_add(env, "writes", f_parse_value("[\"plan-smoke:*\"]"));
    json_object_object_add(allowed, "writes", f_parse_value("[\"@spawned:src\"]"));
    expect(plan, policy, "invalid_policy");
    json_object_object_add(allowed, "writes", f_parse_value("[\"spawned:*\"]"));
    expect(plan, policy, "unauthorized");
    json_object_put(plan); json_object_put(policy);
}
static void source_case(const char *source, const char *named, const char *condition) {
    json_object *errors = json_object_new_array(), *entry;
    plan_source_error(errors, source);
    assert(json_object_array_length(errors) == 1); entry = json_object_array_get_idx(errors, 0);
    assert(!strcmp(f_string(entry, "code"), "invalid_source") && !strcmp(f_string(entry, "condition"), condition));
    assert(strstr(f_string(entry, "message"), named) && f_string(entry, "recovery"));
    json_object_put(errors);
}
static void parse_cases(const char *root) {
    const char *bad[] = {"{\"a\":1,\"a\":2}", "{\"a\":1,\"\\u0061\":2}", "{\"nested\":{\"a\":0,\"a\":0}}", "{", "{\"a\"", "{\"a\":", "{\"a\":[]", "{\"a\":1} trailing", "{\"a\":NaN}", "{\"a\":1e999}", "{\"a\":\"\\u0000\"}", NULL};
    char path[F_PATH], a[65], b[65]; json_object *first, *second; size_t i;
    assert(!f_path(path, sizeof(path), root, "input.json"));
    for (i = 0; bad[i]; i++) {
        assert(!f_write(path, bad[i], strlen(bad[i]), true)); first = plan_read(path);
        /* NUL is valid JSON string data but never a valid contract string. */
        if (i == 10) { assert(first && !plan_text(f_field(first, "a"))); json_object_put(first); }
        else assert(!first);
    }
    assert(!f_write(path, "{}\0junk", 7, true)); assert(!plan_read(path));
    first = f_parse("{\"b\":{\"z\":1,\"a\":2},\"a\":[1,2]}"); second = f_parse("{\"a\":[1,2],\"b\":{\"a\":2,\"z\":1}}");
    assert(!plan_digest(first, a) && !plan_digest(second, b) && !strcmp(a, b));
    json_object_put(first); json_object_put(second);
    {
        char *large = malloc(PLAN_LIMIT + 2); assert(large); memset(large, ' ', PLAN_LIMIT + 1); large[0] = '{'; large[1] = '}';
        assert(!f_write(path, large, PLAN_LIMIT + 1, true)); assert(!plan_read(path)); free(large);
    }
}
/* A caller that already holds the plan digest gets the same check digest and
 * verdicts without recomputing it; a wrong digest binds a different check. */
static void bound_digest_cases(json_object *compiled, json_object *check, json_object *report,
                               const char *subject, const char *expected) {
    char accepted[65], bound[65];
    assert(!plan_digest(compiled, accepted));
    assert(!plan_bound_check_digest(compiled, accepted, "check", bound) && !strcmp(bound, expected));
    assert(plan_report_bound(compiled, accepted, check, report, subject) == PLAN_PASS);
    assert(!plan_bound_check_digest(compiled, subject, "check", bound) && strcmp(bound, expected));
    assert(plan_report_bound(compiled, subject, check, report, subject) == PLAN_INVALID);
    assert(plan_bound_check_digest(compiled, accepted, "missing", bound) == -1);
}
/* One canonical serialization is both the compiled artifact and its digest,
 * and an existing output is never replaced. */
static void canonical_write_cases(const char *root) {
    char path[F_PATH], digest[65], expected[65], file[65];
    json_object *compiled = fixture();
    assert(compiled && !f_path(path, sizeof(path), root, "canonical.json"));
    assert(!plan_digest(compiled, expected));
    assert(!plan_write_canonical(compiled, NULL, digest) && !strcmp(digest, expected));
    assert(!plan_write_canonical(compiled, path, digest) && !strcmp(digest, expected));
    assert(!f_hash(path, file) && !strcmp(file, expected));
    assert(plan_write_canonical(compiled, path, digest) == 1);
    assert(!unlink(path));
    json_object_put(compiled);
}
/* Reachability and dependency order for steps listed in any order: a reversed
 * chain, a diamond, a cycle and a name that is no step. */
static size_t order_position(const size_t *order, size_t count, size_t step) {
    for (size_t at = 0; at < count; at++) if (order[at] == step) return at;
    return count;
}
static void reach_order_cases(void) {
    json_object *steps = f_parse_value("[{\"id\":\"d\",\"needs\":[\"b\",\"c\"]},{\"id\":\"c\",\"needs\":[\"a\"]},"
        "{\"id\":\"b\",\"needs\":[\"a\"]},{\"id\":\"a\",\"needs\":[]}]");
    json_object *errors = json_object_new_array();
    bool reach[PLAN_STEPS][PLAN_STEPS] = {{false}};
    size_t order[PLAN_STEPS], count;
    plan_reachability(steps, reach, errors);
    assert(!json_object_array_length(errors));
    assert(reach[0][1] && reach[0][2] && reach[0][3] && reach[1][3] && reach[2][3]);
    assert(!reach[1][2] && !reach[2][1] && !reach[3][0] && !reach[0][0]);
    count = plan_order(steps, order);
    assert(count == 4 && order[0] == 3 && order_position(order, count, 0) == 3);
    assert(order_position(order, count, 1) < 3 && order_position(order, count, 2) < 3);
    json_object_put(steps);
    steps = f_parse_value("[{\"id\":\"x\",\"needs\":[\"y\"]},{\"id\":\"y\",\"needs\":[\"x\"]},"
        "{\"id\":\"z\",\"needs\":[\"x\",\"nowhere\"]},{\"id\":\"w\",\"needs\":[]}]");
    memset(reach, 0, sizeof(reach));
    plan_reachability(steps, reach, errors);
    assert(json_object_array_length(errors) == 1 && reach[0][0] && reach[1][1] && reach[2][0] && !reach[2][2]);
    assert(plan_order(steps, order) == 1 && order[0] == 3);
    json_object_put(steps);
    /* As the driver starts them: b is listed before c, so it goes first even
     * though c was ready before it. */
    steps = f_parse_value("[{\"id\":\"a\",\"needs\":[]},{\"id\":\"b\",\"needs\":[\"a\"]},{\"id\":\"c\",\"needs\":[]}]");
    assert(plan_order(steps, order) == 3 && order[0] == 0 && order[1] == 1 && order[2] == 2);
    json_object_put(steps); json_object_put(errors);
}
static void report_cases(void) {
    const char *subject = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    char digest[65], changed[65];
    json_object *compiled = json_object_new_object(), *plan = fixture(), *check, *report;
    json_object_object_add(compiled, "plan", plan);
    check = json_object_array_get_idx(f_field(plan, "checks"), 0);
    assert(!plan_check_digest(compiled, "check", digest));
    report = f_parse("{\"schema_version\":2,\"verdict\":\"pass\",\"requirements\":[\"content\"],\"evidence\":\"Checked exact bytes\"}");
    f_string_add(report, "subject_sha256", subject); f_string_add(report, "validator_sha256", digest);
    assert(plan_report(compiled, check, report, subject) == PLAN_PASS);
    bound_digest_cases(compiled, check, report, subject, digest);
    f_string_add(report, "verdict", "fail"); assert(plan_report(compiled, check, report, subject) == PLAN_FAIL);
    f_string_add(report, "verdict", "inconclusive"); assert(plan_report(compiled, check, report, subject) == PLAN_INCONCLUSIVE);
    f_string_add(report, "verdict", "pass");
    f_string_add(check, "definition", "Changed acceptance rubric");
    assert(!plan_check_digest(compiled, "check", changed) && strcmp(digest, changed));
    assert(plan_report(compiled, check, report, subject) == PLAN_INVALID);
    f_string_add(report, "validator_sha256", changed);
    assert(plan_report(compiled, check, report, subject) == PLAN_PASS);
    assert(plan_report(compiled, check, report, changed) == PLAN_INVALID);
    json_object_object_add(report, "requirements", f_parse_value("[\"content\",\"content\"]"));
    assert(plan_report(compiled, check, report, subject) == PLAN_INVALID);
    json_object_object_add(report, "requirements", f_parse_value("[1]"));
    assert(plan_report(compiled, check, report, subject) == PLAN_INVALID);
    json_object_object_add(report, "requirements", f_parse_value("[\"content\"]"));
    json_object_object_add(report, "schema_version", json_object_new_int(1));
    assert(plan_report(compiled, check, report, subject) == PLAN_INVALID);
    json_object_object_del(report, "validator_sha256");
    assert(plan_report(compiled, check, report, subject) == PLAN_PASS);
    f_string_add(report, "verdict", "inconclusive");
    assert(plan_report(compiled, check, report, subject) == PLAN_INVALID);
    assert(plan_report(compiled, check, NULL, subject) == PLAN_INVALID);
    json_object_put(report); json_object_put(compiled);
}
static const char *equals_recipe = "{\"predicate\":\"equals\",\"cases\":[{\"id\":\"case-1\",\"expected\":1}]}";
static json_object *first_record(json_object *report) {
    return json_object_array_get_idx(f_field(report, "evidence_records"), 0);
}
static void seal_observations(json_object *record) {
    char hash[65]; json_object *observations = f_field(record, "observations");
    for (size_t i = 0; i < json_object_array_length(observations); i++) {
        json_object *observation = json_object_array_get_idx(observations, i);
        assert(!plan_digest(f_field(observation, "raw"), hash));
        f_string_add(observation, "raw_sha256", hash);
    }
    assert(!plan_digest(observations, hash)); f_string_add(record, "raw_evidence_sha256", hash);
}
static void bind_report(json_object *compiled, json_object *report) {
    char hash[65];
    assert(!plan_check_digest(compiled, "check", hash)); f_string_add(report, "validator_sha256", hash);
    assert(!plan_recipe_digest(compiled, "check", hash)); f_string_add(first_record(report), "validator_recipe_sha256", hash);
}
static void expect_report(json_object *compiled, json_object *report, enum plan_verdict expected) {
    json_object *check = json_object_array_get_idx(f_field(f_field(compiled, "plan"), "checks"), 0);
    assert(plan_report(compiled, check, report, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == expected);
}
static void structured_measurement_controls(json_object *compiled, json_object *source) {
    json_object *report = plan_canonical(source), *record = first_record(report);
    json_object *raw = f_field(json_object_array_get_idx(f_field(record, "observations"), 0), "raw");
    const char *bad[] = {"\"looks good\"", "{}", "null", "[]", NULL};
    for (size_t i = 0; bad[i]; i++) {
        json_object_object_add(raw, "measurement", f_parse_value(bad[i]));
        seal_observations(record); expect_report(compiled, report, PLAN_INVALID);
    }
    json_object_object_del(raw, "measurement"); seal_observations(record); expect_report(compiled, report, PLAN_INVALID);
    json_object_object_add(raw, "measurement", json_object_new_double(1.5));
    seal_observations(record); expect_report(compiled, report, PLAN_PASS);
    json_object_put(report);
}
static void structured_recipe_controls(json_object *source_compiled, json_object *source_report) {
    json_object *compiled = plan_canonical(source_compiled), *report = plan_canonical(source_report);
    json_object *check = json_object_array_get_idx(f_field(f_field(compiled, "plan"), "checks"), 0);
    const char *bad[] = {
        "{\"predicate\":\"equals\",\"cases\":[{\"id\":\"case-1\",\"expected\":1},{\"id\":\"case-1\",\"expected\":1}]}",
        "{}", "{\"predicate\":\"unsupported\",\"cases\":[{\"id\":\"case-1\",\"expected\":1}]}", NULL};
    for (size_t i = 0; bad[i]; i++) {
        f_string_add(check, "definition", bad[i]); bind_report(compiled, report);
        expect_report(compiled, report, PLAN_INVALID);
    }
    f_string_add(check, "definition", equals_recipe); bind_report(compiled, report);
    expect_report(compiled, report, PLAN_PASS);
    json_object_put(report); json_object_put(compiled);
}
static void structured_failure_controls(json_object *compiled, json_object *source) {
    json_object *report = plan_canonical(source), *record = first_record(report);
    json_object *raw = f_field(json_object_array_get_idx(f_field(record, "observations"), 0), "raw");
    json_object *counts = f_field(record, "counts"), *invocation = f_field(record, "invocation");
    json_object_object_add(raw, "actual", json_object_new_int(0)); seal_observations(record);
    json_object_object_add(counts, "failed", json_object_new_int(1));
    expect_report(compiled, report, PLAN_INVALID); /* Inverted PASS cannot hide a known failed observation. */
    f_string_add(report, "domain_verdict", "fail"); f_string_add(report, "verdict", "fail");
    expect_report(compiled, report, PLAN_FAIL);
    json_object_object_add(counts, "failed", json_object_new_int(0)); expect_report(compiled, report, PLAN_INVALID);
    json_object_object_add(raw, "actual", json_object_new_int(1)); seal_observations(record);
    f_string_add(report, "domain_verdict", "pass"); f_string_add(report, "verdict", "pass"); expect_report(compiled, report, PLAN_PASS);
    json_object_object_add(invocation, "exit_code", json_object_new_int(1)); expect_report(compiled, report, PLAN_INVALID);
    f_string_add(report, "domain_verdict", "fail"); f_string_add(report, "verdict", "fail"); expect_report(compiled, report, PLAN_FAIL);
    json_object_object_add(invocation, "exit_code", json_object_new_int(0));
    f_string_add(report, "domain_verdict", "pass"); f_string_add(report, "verdict", "pass"); expect_report(compiled, report, PLAN_PASS);
    json_object_object_add(record, "case_inventory", json_object_new_array()); expect_report(compiled, report, PLAN_INVALID);
    json_object_put(report);
}
static void structured_metadata_controls(json_object *compiled, json_object *source) {
    json_object *report = plan_canonical(source), *record = first_record(report), *invocation = f_field(record, "invocation");
    json_object_object_add(invocation, "argv", f_parse_value("[1]")); expect_report(compiled, report, PLAN_INVALID);
    json_object_object_add(invocation, "argv", f_parse_value("[\"fixture\"]")); expect_report(compiled, report, PLAN_PASS);
    json_object_object_add(record, "limitations", f_parse_value("[false]")); expect_report(compiled, report, PLAN_INVALID);
    json_object_object_add(record, "limitations", json_object_new_array()); expect_report(compiled, report, PLAN_PASS);
    json_object_put(report);
}
static void assessment_report_cases(json_object *source_compiled, json_object *source_report) {
    json_object *compiled = plan_canonical(source_compiled), *report = plan_canonical(source_report);
    json_object *check = json_object_array_get_idx(f_field(f_field(compiled, "plan"), "checks"), 0);
    json_object *record = first_record(report), *counts = f_field(record, "counts");
    json_object *observation = json_object_array_get_idx(f_field(record, "observations"), 0), *raw = f_field(observation, "raw"), *review;
    f_string_add(check, "method", "assessment"); f_string_add(check, "definition", "Rubric text");
    f_string_add(f_field(json_object_array_get_idx(f_field(f_field(compiled, "plan"), "obligations"), 0), "evaluation"), "method", "assessment");
    f_string_add(observation, "id", "obligation"); json_object_object_add(record, "case_inventory", f_parse_value("[\"obligation\"]"));
    f_string_add(raw, "verdict", "pass"); f_string_add(raw, "explanation", "Accepted");
    review = f_parse("{\"rubric\":\"Rubric text\",\"source_locators\":[\"fixture\"],\"disagreement\":\"None\",\"authority\":\"fixture\"}");
    json_object_object_add(record, "reviewer_decision", review);
    bind_report(compiled, report); seal_observations(record); expect_report(compiled, report, PLAN_PASS);
    f_string_add(raw, "verdict", "fail"); json_object_object_add(counts, "failed", json_object_new_int(1));
    f_string_add(report, "domain_verdict", "fail"); f_string_add(report, "verdict", "fail"); seal_observations(record); expect_report(compiled, report, PLAN_FAIL);
    json_object_object_add(counts, "failed", json_object_new_int(0)); f_string_add(raw, "verdict", "inconclusive");
    f_string_add(report, "domain_verdict", "inconclusive"); f_string_add(report, "verdict", "inconclusive"); seal_observations(record); expect_report(compiled, report, PLAN_INCONCLUSIVE);
    json_object_object_del(review, "authority"); expect_report(compiled, report, PLAN_INVALID);
    f_string_add(review, "authority", "fixture"); expect_report(compiled, report, PLAN_INCONCLUSIVE);
    f_string_add(check, "definition", "Changed rubric"); bind_report(compiled, report); expect_report(compiled, report, PLAN_INVALID);
    f_string_add(review, "rubric", "Changed rubric"); expect_report(compiled, report, PLAN_INCONCLUSIVE);
    json_object_object_add(review, "source_locators", f_parse_value("[7]")); expect_report(compiled, report, PLAN_INVALID);
    json_object_object_add(review, "source_locators", f_parse_value("[\"fixture\"]")); expect_report(compiled, report, PLAN_INCONCLUSIVE);
    json_object_put(report); json_object_put(compiled);
}
static void structured_report_cases(void) {
    const char *subject = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    json_object *compiled = json_object_new_object(), *plan = fixture(), *check, *report, *record;
    assert(plan); json_object_object_add(compiled, "plan", plan); check = json_object_array_get_idx(f_field(plan, "checks"), 0);
    f_string_add(check, "definition", equals_recipe);
    json_object_object_add(plan, "obligations", f_parse_value("[{\"id\":\"obligation\",\"evaluation\":{\"check\":\"check\"},\"required_evidence\":[\"measurements\"]}]"));
    report = f_parse("{\"schema_version\":3,\"execution_status\":\"completed\",\"evidence_status\":\"valid\",\"domain_verdict\":\"pass\",\"verdict\":\"pass\",\"limitations\":[],\"requirements\":[\"content\"],\"evidence\":\"fixture\",\"evidence_records\":[{\"obligation_id\":\"obligation\",\"validator_identity\":\"fixture\",\"invocation\":{\"argv\":[\"fixture\"],\"exit_code\":0},\"environment\":{\"host\":\"local\",\"toolchain\":\"fixture\"},\"case_inventory\":[\"case-1\"],\"observations\":[{\"id\":\"case-1\",\"raw\":{\"measurement\":1,\"actual\":1}}],\"counts\":{\"executed\":1,\"failed\":0,\"skipped\":0},\"limitations\":[]}]}");
    record = first_record(report); f_string_add(report, "subject_sha256", subject); f_string_add(record, "subject_manifest_sha256", subject);
    bind_report(compiled, report); seal_observations(record); expect_report(compiled, report, PLAN_PASS);
    structured_measurement_controls(compiled, report); structured_recipe_controls(compiled, report);
    structured_failure_controls(compiled, report); structured_metadata_controls(compiled, report);
    assessment_report_cases(compiled, report);
    json_object_put(report); json_object_put(compiled);
}
static void distributed_graph_cases(void) {
    json_object *plan = plan_read("tests/fixtures/plan-task/plan.json"), *policy = plan_read("tests/fixtures/plan-task/policy.json");
    assert(plan && policy); expect(plan, policy, NULL);
    json_object *compose = json_object_array_get_idx(f_field(plan, "steps"), 2);
    json_object_object_add(compose, "needs", f_parse_value("[\"produce\"]"));
    expect(plan, policy, "missing_evidence_join");
    json_object_object_add(compose, "needs", f_parse_value("[\"produce\",\"inspect\"]"));
    f_string_add(f_field(compose, "args"), "source_step", "produce"); expect(plan, policy, NULL);
    json_object *validator = json_object_array_get_idx(f_field(plan, "steps"), 1);
    f_string_add(f_field(validator, "args"), "source_step", "produce"); expect(plan, policy, "invalid_step");
    json_object_object_del(f_field(validator, "args"), "source_step");
    json_object *inputs = f_field(f_field(f_field(f_field(plan, "data"), "steps"), "inspect"), "inputs");
    json_object_object_del(inputs, "validation"); expect(plan, policy, "missing_validation_context");
    json_object_object_add(inputs, "validation", f_parse_value("{\"validation\":\"plan\"}"));
    json_object_object_del(json_object_array_get_idx(f_field(plan, "checks"), 0), "step");
    expect(plan, policy, "invalid_verification");
    json_object_put(plan); json_object_put(policy);
}
static void repair_policy_cases(void) {
    json_object *plan = plan_read("tests/fixtures/plan-task/plan.json"), *policy = plan_read("tests/fixtures/plan-task/policy.json");
    json_object_object_add(f_field(plan, "envelope"), "repair_budget", json_object_new_int(1)); expect(plan, policy, "over_budget");
    json_object_object_add(f_field(policy, "envelope"), "repair_budget", json_object_new_int(1)); expect(plan, policy, "missing_repair_context");
    const char *producers[] = {"produce", "compose"};
    for (size_t i = 0; i < 2; i++) {
        json_object *inputs = f_field(f_field(f_field(f_field(plan, "data"), "steps"), producers[i]), "inputs");
        json_object_object_add(inputs, "repair", f_parse("{\"repair\":\"plan\"}"));
    }
    expect(plan, policy, NULL);
    json_object_object_add(f_field(plan, "envelope"), "repair_budget", json_object_new_int(11)); expect(plan, policy, "invalid_policy");
    json_object_put(plan); plan = fixture();
    json_object_object_add(f_field(plan, "envelope"), "repair_budget", json_object_new_int(1)); expect(plan, policy, "unsupported_repair");
    json_object_put(plan); json_object_put(policy);
}
static void check_ownership_cases(void) {
    const char *plans[] = {"tests/fixtures/plan/plan.json", "tests/fixtures/plan-task/plan.json"};
    const char *policies[] = {"tests/fixtures/plan/policy.json", "tests/fixtures/plan-task/policy.json"};
    for (size_t i = 0; i < 2; i++) {
        json_object *plan = plan_read(plans[i]), *policy = plan_read(policies[i]);
        json_object *requirements = f_field(plan, "requirements"), *checks = f_field(plan, "checks");
        json_object *extra = plan_canonical(json_object_array_get_idx(requirements, 0));
        f_string_add(extra, "id", "extra"); json_object_array_add(requirements, extra);
        expect(plan, policy, NULL); /* A check may own several requirements. */
        json_object *orphan = plan_canonical(json_object_array_get_idx(checks, 0));
        f_string_add(orphan, "id", "orphan"); json_object_array_add(checks, orphan);
        expect(plan, policy, "orphan_check");
        json_object_put(plan); json_object_put(policy);
    }
}
static json_object *obligation_set(void) {
    return f_parse_value("[{\"id\":\"content-behavior\",\"requirement\":\"content\",\"intent_ref\":\"objective\",\"subject\":{\"deliverable\":\"report\",\"step\":\"compose\",\"output\":\"report\"},\"criterion\":\"Report has the expected contents\",\"evaluation\":{\"method\":\"executable\",\"check\":\"check\"},\"required_evidence\":[\"subject_sha256\",\"verdict\",\"evidence\"],\"environment\":{\"hosts\":[\"local\"],\"tools\":[\"sh\"],\"effects\":[\"execute\"]},\"completion_rule\":\"verdict=pass\",\"limitations\":[\"fixture-only\"]},{\"id\":\"content-failure\",\"requirement\":\"content\",\"intent_ref\":\"objective\",\"subject\":{\"deliverable\":\"report\",\"step\":\"compose\",\"output\":\"report\"},\"criterion\":\"Incorrect content is rejected\",\"evaluation\":{\"method\":\"executable\",\"check\":\"check\"},\"required_evidence\":[\"subject_sha256\",\"verdict\",\"evidence\"],\"environment\":{\"hosts\":[\"local\"],\"tools\":[\"sh\"],\"effects\":[\"execute\"]},\"completion_rule\":\"verdict=pass\",\"limitations\":[\"fixture-only\"]}]");
}
static void obligation_cases(void) {
    json_object *plan = fixture(), *policy = plan_read("tests/fixtures/plan/policy.json"), *obligations;
    assert(plan && policy); obligations = obligation_set(); assert(obligations);
    json_object_object_add(plan, "obligations", obligations); expect(plan, policy, NULL);
    json_object_object_add(plan, "obligations", obligation_set());
    json_object_object_add(json_object_array_get_idx(f_field(plan, "obligations"), 0), "subject", f_parse_value("{\"deliverable\":\"report\",\"step\":\"spawn\",\"output\":\"report\"}"));
    expect(plan, policy, "impossible_evaluation");

    json_object_object_add(plan, "obligations", obligation_set());
    json_object_object_add(json_object_array_get_idx(f_field(plan, "obligations"), 0), "required_evidence", f_parse_value("[\"subject_sha256\",\"verdict\"]"));
    expect(plan, policy, "missing_required_evidence");

    json_object_object_add(plan, "obligations", obligation_set());
    json_object_object_add(json_object_array_get_idx(f_field(plan, "obligations"), 0), "required_evidence", f_parse_value("[\"subject_sha256\",\"verdict\",\"evidence\",\"content-failure\"]"));
    json_object_object_add(json_object_array_get_idx(f_field(plan, "obligations"), 1), "required_evidence", f_parse_value("[\"subject_sha256\",\"verdict\",\"evidence\",\"content-behavior\"]"));
    expect(plan, policy, "circular_evidence");

    json_object_object_add(plan, "obligations", obligation_set()); f_string_add(plan, "objective", "Improve performance while preserving text content");
    obligations = plan_obligations_reviews(plan); assert(json_object_array_length(obligations) == 2); json_object_put(obligations); json_object_put(plan); json_object_put(policy);
}
#include "test_plan_bundle.inc"
#include "test_plan_simple.inc"
/* validate reports diagnostics, and projects coverage and obligations, for a
 * draft that fails validation; a missing or mistyped member must not abort. */
static void expect_cli(const char *root, json_object *plan, json_object *policy, const char *assets, const char *code) {
    char plan_path[F_PATH], policy_path[F_PATH];
    char *argv[] = {"validate", plan_path, policy_path, (char *)root, "--assets-dir", (char *)assets, NULL};
    json_object *result, *diagnostics; size_t i; bool found = false;
    assert(!f_path(plan_path, sizeof(plan_path), root, "missing-plan.json") && !f_path(policy_path, sizeof(policy_path), root, "missing-policy.json"));
    assert(!json_object_to_file(plan_path, plan) && !json_object_to_file(policy_path, policy));
    result = plan_cli(assets ? 6 : 4, argv);
    assert(result && !json_object_get_boolean(f_field(result, "ok")));
    diagnostics = f_field(f_field(result, "data"), "diagnostics");
    for (i = 0; i < json_object_array_length(diagnostics); i++)
        if (!strcmp(f_string(json_object_array_get_idx(diagnostics, i), "code"), code)) found = true;
    if (!found) fprintf(stderr, "%s\n", json_object_to_json_string(result));
    assert(found && json_object_is_type(f_field(f_field(result, "data"), "obligations"), json_type_array));
    json_object_put(result); unlink(plan_path); unlink(policy_path);
}
static void missing_member_cases(const char *root) {
    const char *const wrong[] = {NULL, "\"x\"", "7", "{}"};
    json_object *plan, *policy = plan_read("tests/fixtures/plan/policy.json"), *verifier;
    size_t i;
    for (i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        plan = fixture();
        if (wrong[i]) json_object_object_add(plan, "requirements", f_parse_value(wrong[i]));
        else json_object_object_del(plan, "requirements");
        expect_cli(root, plan, policy, NULL, "invalid_collection"); json_object_put(plan);
        plan = fixture();
        json_object_object_add(plan, "obligations", f_parse_value(wrong[i] ? wrong[i] : "[\"x\"]"));
        expect_cli(root, plan, policy, NULL, wrong[i] ? "invalid_collection" : "invalid_obligation"); json_object_put(plan);
    }
    plan = fixture(); json_object_object_add(plan, "obligations", obligation_set());
    json_object_object_del(json_object_array_get_idx(f_field(plan, "deliverables"), 0), "step");
    expect_cli(root, plan, policy, NULL, "impossible_evaluation"); json_object_put(plan);
    plan = fixture(); json_object_object_add(plan, "obligations", obligation_set());
    json_object_object_del(json_object_array_get_idx(f_field(plan, "deliverables"), 0), "output");
    expect_cli(root, plan, policy, NULL, "impossible_evaluation"); json_object_put(plan);
    plan = fixture(); add_verifier(plan, "@input/verifier");
    verifier = f_field(f_field(f_field(plan, "data"), "inputs"), "verifier");
    json_object_object_add(verifier, "asset", json_object_new_int(7));
    expect_cli(root, plan, policy, root, "invalid_asset"); json_object_put(plan); json_object_put(policy);
    plan = plan_read("tests/fixtures/plan-task/plan.json"); policy = plan_read("tests/fixtures/plan-task/policy.json");
    json_object_object_add(f_field(plan, "envelope"), "repair_budget", json_object_new_int(1));
    json_object_object_add(f_field(policy, "envelope"), "repair_budget", json_object_new_int(1));
    json_object_object_del(f_field(f_field(f_field(plan, "data"), "steps"), "compose"), "inputs");
    expect_cli(root, plan, policy, NULL, "missing_repair_context"); json_object_put(plan); json_object_put(policy);
}
#include "test_plan_text.inc"
#include "test_epic.inc"
int main(void) {
    char root[] = "/tmp/hydra-plan-unit.XXXXXX";
    assert(mkdtemp(root)); f_home = root; f_hydra = "hydra";
    terminal_cases(); graph_cases(); spawned_scope_cases(); distributed_graph_cases();
    repair_policy_cases(); check_ownership_cases(); obligation_cases(); parse_cases(root); report_cases(); structured_report_cases();
    bundle_cases(root); missing_member_cases(root); simple_lowering_cases();
    simple_default_cases(); command_check_cases(); parallel_simple_cases(); human_simple_cases(); review_simple_cases(); round_cases(); round_order_cases(); push_cases(); repository_cases(); checks_cases(); review_verdict_cases(); protect_cases();
    canonical_write_cases(root); epic_cases(); epic_each_cases(); epic_state_cases(root); epic_criteria_cases(root); epic_notes_cases(root); epic_stall_cases(root); reach_order_cases(); printed_text_cases(); long_command_cases(); checks_pages_cases();
    source_case("/nonexistent/hydra-plan-source", "/nonexistent/hydra-plan-source", "missing_directory");
    { char real[F_PATH]; assert(realpath(root, real)); source_case(root, real, "not_repository"); }
    assert(!f_remove_tree(root));
    puts("planning graph, policy, canonical JSON and parser checks passed"); return 0;
}
