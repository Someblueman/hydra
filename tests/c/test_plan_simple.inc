/* The short plan form: lowering is exact and every malformed draft is named. */
static json_object *simple_draft(void) { return plan_read("tests/fixtures/plan-simple/draft.json"); }
static json_object *simple_policy(void) { return plan_read("tests/fixtures/plan-simple/policy.json"); }
static void expect_simple(json_object *draft, json_object *policy, const char *code) {
    json_object *errors = json_object_new_array(), *lowered = plan_simple_lower(draft, policy, errors);
    bool found = false;
    assert(!lowered);
    for (size_t i = 0; i < json_object_array_length(errors); i++)
        if (!strcmp(f_string(json_object_array_get_idx(errors, i), "code"), code)) found = true;
    if (!found) fprintf(stderr, "%s\n", json_object_to_json_string(errors));
    assert(found);
    json_object_put(errors); json_object_put(draft);
}
static void simple_step_set(json_object *draft, size_t index, const char *key, const char *json) {
    json_object *step = json_object_array_get_idx(f_field(draft, "steps"), index);
    if (json) json_object_object_add(step, key, f_parse_value(json));
    else json_object_object_del(step, key);
}
static void simple_lowering_cases(void) {
    json_object *draft = simple_draft(), *policy = simple_policy(), *expected = plan_read("tests/fixtures/plan-simple/lowered.json");
    json_object *errors = json_object_new_array(), *lowered, *two;
    assert(draft && policy && expected && plan_simple(draft) && !plan_simple(expected));
    lowered = plan_simple_lower(draft, policy, errors);
    if (!lowered) fprintf(stderr, "%s\n", json_object_to_json_string(errors));
    /* The lowered plan equals the hand-written schema 1 plan and validates under the guided policy. */
    assert(lowered && json_object_equal(lowered, expected) && !plan_validate(lowered, policy, errors));
    json_object_put(lowered);
    /* plan_lowered passes schema 1 through unchanged. */
    lowered = plan_lowered(expected, policy, errors);
    assert(lowered == expected); json_object_put(lowered);
    json_object_put(errors); json_object_put(expected); json_object_put(draft);

    draft = simple_draft(); json_object_object_add(draft, "envelope", json_object_new_object()); expect_simple(draft, policy, "invalid_plan");
    draft = simple_draft(); json_object_object_del(draft, "done_when"); expect_simple(draft, policy, "invalid_collection");
    draft = simple_draft(); simple_step_set(draft, 0, "run", "[\"true\"]"); expect_simple(draft, policy, "invalid_step");
    draft = simple_draft(); simple_step_set(draft, 1, "id", "\"spawn-worker\""); expect_simple(draft, policy, "invalid_step");
    draft = simple_draft(); simple_step_set(draft, 1, "id", "\"implement\""); expect_simple(draft, policy, "invalid_step");
    draft = simple_draft(); simple_step_set(draft, 0, "needs", "[\"check\"]"); expect_simple(draft, policy, "missing_dependency");
    draft = simple_draft(); simple_step_set(draft, 1, "timeout", "0"); expect_simple(draft, policy, "invalid_step");
    draft = simple_draft(); simple_step_set(draft, 1, "profile", "\"codex\""); expect_simple(draft, policy, "invalid_step");
    /* A check must follow an agent step, since it checks that step's commit. */
    draft = simple_draft(); simple_step_set(draft, 1, "needs", "[]"); expect_simple(draft, policy, "invalid_verification");
    /* What the last agent step leaves is what lands, so it needs a check after it. */
    draft = simple_draft();
    json_object_array_add(f_field(draft, "steps"), f_parse("{\"id\":\"late\",\"agent\":\"Tidy up\"}"));
    expect_simple(draft, policy, "unchecked_step");
    /* done_when names a run step. */
    draft = simple_draft();
    json_object_object_add(json_object_array_get_idx(f_field(draft, "done_when"), 0), "check", json_object_new_string("implement"));
    expect_simple(draft, policy, "invalid_record");
    /* Without one authorized profile the agent step must name its own. */
    two = simple_policy();
    json_object_array_add(f_field(f_field(two, "envelope"), "tools"), json_object_new_string("profile:claude"));
    draft = simple_draft(); expect_simple(draft, two, "unsupported_profile");
    draft = simple_draft(); simple_step_set(draft, 0, "profile", "\"claude\"");
    errors = json_object_new_array(); lowered = plan_simple_lower(draft, two, errors);
    assert(lowered && !strcmp(f_string(f_field(json_object_array_get_idx(f_field(lowered, "steps"), 1), "args"), "profile"), "claude"));
    json_object_put(lowered); json_object_put(errors); json_object_put(draft); json_object_put(two);
    /* A tool the policy lacks is reported by validation of the lowered plan. */
    draft = simple_draft(); simple_step_set(draft, 1, "run", "[\"npm\",\"test\"]");
    errors = json_object_new_array(); lowered = plan_simple_lower(draft, policy, errors);
    assert(lowered && plan_validate(lowered, policy, errors));
    assert(strstr(json_object_to_json_string_ext(errors, JSON_C_TO_STRING_PLAIN), "\"code\":\"unauthorized\""));
    json_object_put(lowered); json_object_put(errors); json_object_put(draft);
    /* An explicit id and worker are kept; the shape check needs no policy. */
    draft = simple_draft();
    json_object_object_add(draft, "id", json_object_new_string("greeting"));
    json_object_object_add(draft, "worker", json_object_new_string("greeting-worker"));
    errors = json_object_new_array(); lowered = plan_simple_lower(draft, NULL, errors);
    assert(lowered && !strcmp(f_string(lowered, "id"), "greeting") &&
           !strcmp(f_string(f_field(json_object_array_get_idx(f_field(lowered, "steps"), 0), "args"), "branch"), "greeting-worker"));
    json_object_put(lowered); json_object_put(errors); json_object_put(draft);
    json_object_put(policy);
}

static void simple_default_cases(void) {
    json_object *draft, *policy = simple_policy(), *errors, *lowered, *two;
    /* Steps run in order by default, so a second check still follows the agent step. */
    draft = simple_draft();
    json_object_array_add(f_field(draft, "steps"), f_parse("{\"id\":\"again\",\"run\":[\"make\",\"check\"]}"));
    simple_step_set(draft, 1, "needs", NULL);
    json_object_array_add(f_field(draft, "done_when"), f_parse("{\"criterion\":\"It still passes\",\"check\":\"again\"}"));
    errors = json_object_new_array(); lowered = plan_simple_lower(draft, policy, errors);
    if (!lowered) fprintf(stderr, "%s\n", json_object_to_json_string(errors));
    assert(lowered && !plan_validate(lowered, policy, errors));
    json_object_put(lowered); json_object_put(errors); json_object_put(draft);
    /* A long ID is cut for the worker's name where the name stays an ID. */
    draft = simple_draft();
    json_object_object_add(draft, "id", json_object_new_string("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-bcde"));
    errors = json_object_new_array(); lowered = plan_simple_lower(draft, policy, errors);
    assert(lowered && plan_id(f_string(f_field(json_object_array_get_idx(f_field(lowered, "steps"), 0), "args"), "branch")));
    json_object_put(lowered); json_object_put(errors); json_object_put(draft);
    /* A policy without tools is an error of the policy, not a crash. */
    two = simple_policy(); json_object_object_del(f_field(two, "envelope"), "tools");
    draft = simple_draft(); expect_simple(draft, two, "unsupported_profile");
    json_object_put(two);
    json_object_put(policy);
}
/* A command check is schema 1 only and consumes an agent step's commit on its own head. */
static void command_check_cases(void) {
    json_object *policy = simple_policy(), *plan = plan_read("tests/fixtures/plan-simple/lowered.json"), *check;
    assert(plan && policy);
    expect(plan, policy, NULL);
    check = json_object_array_get_idx(f_field(plan, "checks"), 0);
    json_object_object_add(f_field(f_field(f_field(f_field(plan, "data"), "steps"), "check"), "inputs"), "subject",
                           f_parse_value("{\"step\":\"implement\",\"output\":\"summary\"}"));
    json_object_object_add(json_object_array_get_idx(f_field(plan, "deliverables"), 0), "output", json_object_new_string("summary"));
    expect(plan, policy, "invalid_verification");
    f_string_add(check, "method", "executable");
    expect(plan, policy, NULL);
    json_object_put(plan); json_object_put(policy);
}

/* Two agents on branches of their own, merged and checked on the worker branch;
 * extra, when given, goes in at index. */
static json_object *parallel_draft(const char *extra, size_t index) {
    static const char *const base[] = {
        "{\"id\":\"api\",\"branch\":\"s-api\",\"agent\":\"A\"}", "{\"id\":\"ui\",\"branch\":\"s-ui\",\"agent\":\"B\"}",
        "{\"id\":\"combine\",\"merge\":[\"api\",\"ui\"]}", "{\"id\":\"check\",\"run\":[\"make\",\"check\"]}"};
    json_object *draft = simple_draft(), *steps = json_object_new_array();
    for (size_t i = 0; i < 4; i++) {
        if (extra && i == index) json_object_array_add(steps, f_parse(extra));
        json_object_array_add(steps, f_parse(base[i]));
    }
    json_object_object_add(draft, "worker", json_object_new_string("search"));
    json_object_object_add(draft, "steps", steps);
    return draft;
}
static json_object *lowered_ok(json_object *draft, json_object *policy) {
    json_object *errors = json_object_new_array(), *lowered = plan_simple_lower(draft, policy, errors);
    if (!lowered || plan_validate(lowered, policy, errors)) { fprintf(stderr, "%s\n", json_object_to_json_string(errors)); assert(false); }
    json_object_put(errors); json_object_put(draft);
    return lowered;
}
static void refuse_parallel(const char *extra, size_t index, json_object *policy, const char *code) {
    expect_simple(parallel_draft(extra, index), policy, code);
}
/* A question for the user lowers to a step that names its question and runs no
 * tool. */
static void human_simple_cases(void) {
    json_object *policy = simple_policy(), *draft, *plan, *step;
    char long_question[PLAN_QUESTION_LIMIT + 64];
    draft = simple_draft();
    json_object_array_add(f_field(draft, "steps"), f_parse("{\"id\":\"look\",\"human\":\"Is it [right]: \\\"yes\\\" & #1?\"}"));
    plan = lowered_ok(draft, policy);
    step = plan_find(f_field(plan, "steps"), "look");
    assert(plan_human(step) && !strcmp(f_string(step, "role"), "verify") && !json_object_array_length(f_field(step, "writes")) &&
           !f_field(f_field(step, "args"), "timeout") && !strcmp(f_string(f_field(step, "args"), "question"), "Is it [right]: \"yes\" & #1?"));
    /* The user's time is not part of the plan's. */
    draft = simple_draft(); step = lowered_ok(draft, policy);
    assert(json_object_get_int(f_field(f_field(plan, "envelope"), "timeout_seconds")) == json_object_get_int(f_field(f_field(step, "envelope"), "timeout_seconds")));
    json_object_put(step);
    /* Nothing may change the head while the question is open. */
    step = plan_canonical(plan_find(f_field(plan, "steps"), "implement"));
    f_string_add(step, "id", "late"); json_object_array_add(f_field(plan, "steps"), step);
    json_object_object_add(f_field(plan, "envelope"), "timeout_seconds", json_object_new_int(7200));
    json_object_object_add(f_field(policy, "envelope"), "timeout_seconds", json_object_new_int(7200));
    expect(plan, policy, "write_conflict");
    json_object_put(plan);
    (void)snprintf(long_question, sizeof(long_question), "{\"id\":\"look\",\"human\":\"%0*d\"}", (int)PLAN_QUESTION_LIMIT + 1, 0);
    draft = simple_draft(); json_object_array_add(f_field(draft, "steps"), f_parse(long_question)); expect_simple(draft, policy, "invalid_step");
    draft = simple_draft(); json_object_array_add(f_field(draft, "steps"), f_parse("{\"id\":\"look\",\"human\":\"ok?\",\"profile\":\"codex\"}")); expect_simple(draft, policy, "invalid_step");
    json_object_put(policy);
}
static json_object *review_policy(void) {
    json_object *policy = simple_policy(), *limits = f_field(policy, "envelope");
    json_object_array_add(f_field(limits, "tools"), json_object_new_string("profile:claude"));
    json_object_object_add(limits, "timeout_seconds", json_object_new_int(7200));
    json_object_object_add(limits, "max_heads", json_object_new_int(4));
    return policy;
}
static json_object *review_draft(const char *review) {
    json_object *draft = simple_draft();
    simple_step_set(draft, 0, "profile", "\"codex\"");
    if (review) json_object_array_add(f_field(draft, "steps"), f_parse(review));
    return draft;
}
/* A review lowers to an agent step on a head of its own and a step that asks
 * the user unless it approves. */
static void review_simple_cases(void) {
    const char *const reviewed = "{\"id\":\"look\",\"review\":\"Is it sound?\",\"profile\":\"claude\"}";
    json_object *policy = review_policy(), *plan, *review, *gate, *copy, *errors;
    plan = lowered_ok(review_draft(reviewed), policy);
    review = plan_find(f_field(plan, "steps"), "look"); gate = plan_find(f_field(plan, "steps"), "look-verdict");
    assert(plan_review_step(review) && !plan_commits(review) && plan_review_gate(gate) && !plan_review_gate(review));
    assert(!strcmp(f_string(f_field(review, "args"), "review"), "implement") &&
           strcmp(f_string(f_field(review, "args"), "head"), f_string(f_field(gate, "args"), "head")) &&
           strstr(f_string(f_field(review, "args"), "prompt"), "Is it sound?"));
    /* The validator holds a hand-written review to the same rules. */
    copy = plan_canonical(plan); f_string_add(f_field(plan_find(f_field(copy, "steps"), "look"), "args"), "profile", "codex");
    expect(copy, policy, "review_not_independent"); json_object_put(copy);
    copy = plan_canonical(plan); f_string_add(f_field(plan_find(f_field(copy, "steps"), "look"), "args"), "head", f_string(f_field(gate, "args"), "head"));
    expect(copy, policy, "invalid_review"); json_object_put(copy);
    copy = plan_canonical(plan); f_string_add(f_field(plan_find(f_field(copy, "steps"), "look-verdict"), "args"), "review", "implement");
    expect(copy, policy, "unused_review"); json_object_put(copy);
    json_object_put(plan);
    expect_simple(review_draft("{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"verdict\":\"check\"}"), policy, "invalid_step");
    expect_simple(review_draft("{\"id\":\"look\",\"review\":\"ok?\",\"run\":[\"true\"]}"), policy, "invalid_step");
    /* A required review is added to a short plan and demanded of a full one. */
    plan = lowered_ok(review_draft(NULL), policy);
    f_string_add(policy, "review", "claude");
    expect(plan, policy, "review_required"); json_object_put(plan);
    plan = lowered_ok(review_draft(NULL), policy);
    assert(plan_review_step(plan_find(f_field(plan, "steps"), "final-review")));
    json_object_put(plan);
    plan = lowered_ok(review_draft(reviewed), policy);
    assert(!plan_find(f_field(plan, "steps"), "final-review"));
    json_object_put(plan);
    /* The author is the one other profile, so the draft need not name it. */
    errors = json_object_new_array(); copy = simple_draft(); plan = plan_simple_lower(copy, policy, errors);
    assert(plan && !strcmp(f_string(f_field(plan_find(f_field(plan, "steps"), "implement"), "args"), "profile"), "codex"));
    json_object_put(copy); json_object_put(plan); json_object_put(errors); json_object_put(policy);
}
/* Protected paths add one gate at the end, which a full plan has to bring. */
static void protect_cases(void) {
    static const char *const refused[] = {"[]", "[\"\"]", "[1]", "[\"/etc\"]", "[\"a/../b\"]", "[\"..\"]", "[\":(exclude)a\"]", "[\"a\",\"a\"]", "[\"a\\nb\"]"};
    json_object *policy = simple_policy(), *plan = lowered_ok(simple_draft(), policy), *gate, *copy;
    json_object_object_add(policy, "protected", f_parse_value("[\"db\",\"*.sql\",\"a..b/..c\"]"));
    expect(plan, policy, "protection_required"); json_object_put(plan);
    plan = lowered_ok(simple_draft(), policy);
    gate = plan_find(f_field(plan, "steps"), "protected-paths");
    assert(plan_protect_gate(gate) && plan_has(f_field(gate, "needs"), "check") && plan_has(f_field(gate, "needs"), "implement"));
    /* A gate for fewer paths, or before the last commit, protects nothing. */
    copy = plan_canonical(plan);
    json_object_object_add(f_field(plan_find(f_field(copy, "steps"), "protected-paths"), "args"), "protect", f_parse_value("[\"db\"]"));
    expect(copy, policy, "protection_required"); json_object_put(copy);
    copy = plan_canonical(plan);
    json_object_object_add(plan_find(f_field(copy, "steps"), "protected-paths"), "needs", f_parse_value("[\"spawn-worker\"]"));
    expect(copy, policy, "protection_required"); json_object_put(copy);
    json_object_put(plan);
    copy = simple_draft(); json_object_array_add(f_field(copy, "steps"), f_parse("{\"id\":\"x\",\"protect\":[\"db\"]}")); expect_simple(copy, policy, "invalid_step");
    json_object_put(policy);
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        json_object *paths = f_parse_value(refused[i]);
        assert(!plan_protect_paths(paths)); json_object_put(paths);
    }
}
/* Only a last line of exactly the asked form is a verdict. */
static json_object *args_at(json_object *plan, const char *step) { return f_field(plan_find(f_field(plan, "steps"), step), "args"); }
static json_object *with_steps(const char *steps) {
    json_object *draft = simple_draft();
    json_object_object_add(draft, "steps", f_parse_value(steps));
    return draft;
}
/* Rejected work goes back to its author: the rounds are steps of the plan. */
static void round_cases(void) {
    json_object *policy = review_policy(), *plan, *copy, *steps;
    f_int_add(f_field(policy, "envelope"), "timeout_seconds", 86400); f_int_add(f_field(policy, "envelope"), "max_heads", 8);
    plan = lowered_ok(review_draft("{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"rounds\":2}"), policy);
    steps = f_field(plan, "steps");
    assert(!strcmp(f_string(args_at(plan, "look-fix"), "fixes"), "look") && !strcmp(f_string(args_at(plan, "check-2"), "repeats"), "check"));
    assert(!strcmp(f_string(args_at(plan, "look-2"), "repeats"), "look") && !strcmp(f_string(args_at(plan, "look-2"), "review"), "look-fix"));
    assert(!strcmp(f_string(args_at(plan, "look-fix-2"), "fixes"), "look-2") && !strcmp(f_string(args_at(plan, "check-3"), "repeats"), "check-2"));
    assert(!strcmp(f_string(args_at(plan, "look-verdict"), "review"), "look-3") && !plan_find(steps, "look-4"));
    assert(!strcmp(f_string(args_at(plan, "look-3"), "head"), f_string(args_at(plan, "look"), "head")));
    /* What counts as done is checked on the last commit. */
    assert(!strcmp(f_string(json_object_array_get_idx(f_field(plan, "requirements"), 0), "check"), "check-3"));
    /* The validator holds hand-written rounds to the same rules. */
    copy = plan_canonical(plan); f_string_add(args_at(copy, "look-fix"), "fixes", "check"); expect(copy, policy, "invalid_round"); json_object_put(copy);
    copy = plan_canonical(plan); json_object_object_add(args_at(copy, "check-2"), "argv", f_parse_value("[\"make\"]"));
    expect(copy, policy, "invalid_round"); json_object_put(copy);
    copy = plan_canonical(plan); json_object_object_del(args_at(copy, "look-2"), "repeats"); expect(copy, policy, "invalid_review"); json_object_put(copy);
    /* The verdict of a later round speaks only for the same or later work. */
    copy = plan_canonical(plan);
    json_object_object_add(args_at(copy, "look-2"), "review", json_object_new_string(f_string(args_at(plan, "look"), "review")));
    json_object_object_add(args_at(copy, "look"), "review", json_object_new_string("look-fix"));
    expect(copy, policy, "invalid_round"); json_object_put(copy);
    copy = plan_canonical(plan); f_string_add(args_at(copy, "check-2"), "fixes", "look"); expect(copy, policy, "invalid_step"); json_object_put(copy);
    json_object_put(plan);
    expect_simple(review_draft("{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"rounds\":6}"), policy, "invalid_step");
    expect_simple(review_draft("{\"id\":\"late\",\"run\":[\"make\",\"check\"],\"rounds\":1}"), policy, "invalid_step");
    expect_simple(review_draft("{\"id\":\"late\",\"agent\":\"x\",\"fixes\":\"check\"}"), policy, "invalid_step");
    json_object_put(policy);
}
static void round_order_cases(void) {
    json_object *policy = review_policy(), *plan;
    f_int_add(f_field(policy, "envelope"), "timeout_seconds", 86400); f_int_add(f_field(policy, "envelope"), "max_heads", 8);
    /* A check beside the review waits its turn, listed before it or after it. */
    plan = lowered_ok(with_steps("[{\"id\":\"implement\",\"agent\":\"x\",\"profile\":\"codex\"},{\"id\":\"check\",\"run\":[\"make\",\"check\"]},"
        "{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"needs\":[\"implement\"]}]"), policy);
    assert(plan_has(f_field(plan_find(f_field(plan, "steps"), "look-fix"), "needs"), "check") && plan_find(f_field(plan, "steps"), "check-2"));
    json_object_put(plan);
    plan = lowered_ok(with_steps("[{\"id\":\"implement\",\"agent\":\"x\",\"profile\":\"codex\"},{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\"},"
        "{\"id\":\"check\",\"run\":[\"make\",\"check\"],\"needs\":[\"implement\"]}]"), policy);
    assert(plan_has(f_field(plan_find(f_field(plan, "steps"), "check"), "needs"), "look-verdict") && !plan_find(f_field(plan, "steps"), "check-2"));
    json_object_put(plan);
    /* Two checks that do not wait for each other stay checks when a round does them again. */
    plan = lowered_ok(f_parse_value("{\"objective\":\"x\",\"steps\":[{\"id\":\"implement\",\"agent\":\"x\",\"profile\":\"codex\"},"
        "{\"id\":\"check\",\"run\":[\"make\",\"check\"]},{\"id\":\"lint\",\"run\":[\"make\",\"lint\"],\"needs\":[\"implement\"]},"
        "{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"needs\":[\"check\",\"lint\"],\"rounds\":2}],"
        "\"done_when\":[{\"criterion\":\"a\",\"check\":\"check\"},{\"criterion\":\"b\",\"check\":\"lint\"}]}"), policy);
    assert(!json_object_array_length(f_field(plan_find(f_field(plan, "steps"), "lint"), "writes")) && plan_find(f_field(plan, "steps"), "lint-3"));
    json_object_put(plan);
    /* A review on a branch of its own: what is merged is the last fix. */
    plan = lowered_ok(with_steps("[{\"id\":\"part\",\"agent\":\"x\",\"profile\":\"codex\",\"branch\":\"side\"},"
        "{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"branch\":\"side\"},{\"id\":\"join\",\"merge\":[\"part\"]},"
        "{\"id\":\"check\",\"run\":[\"make\",\"check\"]}]"), policy);
    assert(plan_has(f_field(args_at(plan, "join"), "merge"), "look-fix") && !strcmp(f_string(args_at(plan, "look-fix"), "head"), "side"));
    json_object_put(plan);
    /* Two reviews: the second looks at what the first one's rounds left. */
    json_object_array_add(f_field(f_field(policy, "envelope"), "tools"), json_object_new_string("profile:agy"));
    f_string_add(policy, "review", "agy");
    plan = lowered_ok(review_draft("{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\"}"), policy);
    assert(!strcmp(f_string(args_at(plan, "final-review"), "review"), "look-fix") && !strcmp(f_string(args_at(plan, "final-review-2"), "review"), "final-review-fix"));
    json_object_put(plan);
    f_int_add(policy, "rounds", 0);
    plan = lowered_ok(review_draft(NULL), policy);
    assert(!plan_find(f_field(plan, "steps"), "final-review-fix") && !strcmp(f_string(args_at(plan, "final-review-verdict"), "review"), "final-review"));
    json_object_put(plan); json_object_put(policy);
}
/* A push comes after everything that has to approve the work, whatever the
 * policy adds, and goes only where the policy allows it. */
static void push_cases(void) {
    const char *const push = "{\"id\":\"push\",\"push\":\"hydra/x\",\"pull_request\":true}";
    json_object *policy = review_policy(), *plan, *copy, *draft, *steps;
    f_int_add(f_field(policy, "envelope"), "timeout_seconds", 86400); f_int_add(f_field(policy, "envelope"), "max_heads", 8);
    draft = review_draft(push); json_object_array_add(f_field(draft, "steps"), f_parse("{\"id\":\"ci\",\"checks\":\"push\"}"));
    plan = plan_simple_lower(draft, policy, copy = json_object_new_array()); json_object_put(copy);
    expect(plan, policy, "push_not_allowed"); f_string_add(policy, "push", "other/*"); expect(plan, policy, "push_not_allowed");
    json_object_put(plan);
    f_string_add(policy, "push", "hydra/*"); f_string_add(policy, "review", "claude"); json_object_object_add(policy, "protected", f_parse_value("[\"db\"]"));
    plan = lowered_ok(draft, policy); steps = f_field(plan, "steps");
    assert(plan_push_step(plan_find(steps, "push")) && plan_checks_step(plan_find(steps, "ci")) && plan_checks_gate(plan_find(steps, "ci-verdict")));
    assert(plan_has(f_field(plan_find(steps, "push"), "needs"), "protected-paths") && plan_has(f_field(plan_find(steps, "push"), "needs"), "final-review-verdict"));
    assert(!strcmp(f_string(f_field(f_field(f_field(f_field(f_field(plan, "data"), "steps"), "push"), "inputs"), "subject"), "step"), "final-review-fix"));
    /* The validator holds a hand-written push to the same rules. */
    copy = plan_canonical(plan); json_object_object_add(plan_find(f_field(copy, "steps"), "push"), "needs", f_parse_value("[\"spawn-worker\",\"final-review-fix\"]"));
    expect(copy, policy, "early_push"); json_object_put(copy);
    copy = plan_canonical(plan); f_string_add(args_at(copy, "push"), "push", "hydra/../main"); expect(copy, policy, "invalid_step"); json_object_put(copy);
    copy = plan_canonical(plan); f_string_add(args_at(copy, "ci"), "checks", "check"); expect(copy, policy, "invalid_checks"); json_object_put(copy);
    copy = plan_canonical(plan); f_string_add(args_at(copy, "ci-verdict"), "checks", "push"); expect(copy, policy, "invalid_checks"); json_object_put(copy);
    json_object_put(plan);
    draft = review_draft(push); json_object_array_add(f_field(draft, "steps"), f_parse("{\"id\":\"late\",\"agent\":\"x\",\"profile\":\"codex\"}"));
    expect_simple(draft, policy, "early_push");
    expect_simple(with_steps("[{\"id\":\"push\",\"push\":\"hydra/x\"}]"), policy, "invalid_push");
    json_object_put(policy);
    assert(plan_push_branch("hydra/a.b-c_1", false) && plan_push_branch("hydra/*", true) && plan_push_branch("*", true) && !plan_push_branch("hydra/*", false));
    assert(!plan_push_branch("-x", false) && !plan_push_branch("a//b", false) && !plan_push_branch("a..b", false) && !plan_push_branch("a.lock", false) &&
           !plan_push_branch("a/", false) && !plan_push_branch("/a", false) && !plan_push_branch("a b", false) && !plan_push_branch("HEAD", false) &&
           !plan_push_branch("/*", true) && !plan_push_branch("", true) && !plan_push_branch("a:b", false));
}
static void repository_cases(void) {
    static const struct { const char *url, *host, *name; } cases[] = {
        {"https://github.com/acme/api.git", "github.com", "acme/api"}, {"git@github.com:acme/api", "github.com", "acme/api"},
        {"ssh://git@git.example:2222/acme/api.git/", "git.example", "acme/api"}, {"git@git.example:/acme/api.git", "git.example", "acme/api"},
        {"ssh://git@ssh.github.com:443/acme/api.git", "github.com", "acme/api"},
        {"/srv/git/api.git", NULL, NULL}, {"../api", NULL, NULL}, {"https://github.com/acme", NULL, NULL}, {"https://github.com/a/b/c", NULL, NULL}, {"", NULL, NULL}};
    char host[64], name[64];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bool found = plan_push_repository(cases[i].url, host, sizeof(host), name, sizeof(name));
        if (found != (cases[i].host != NULL)) fprintf(stderr, "repository %s\n", cases[i].url);
        assert(found == (cases[i].host != NULL) && (!found || (!strcmp(host, cases[i].host) && !strcmp(name, cases[i].name))));
    }
}
/* Only a whole and finished set of good checks is green. */
static void checks_cases(void) {
#define DONE(conclusion) "{\"name\":\"x\",\"status\":\"completed\",\"conclusion\":\"" conclusion "\"}"
#define ANSWER(total, rows) "{\"total\":" total ",\"rows\":[" rows "]}"
#define SUITE(app, status, conclusion, runs) "{\"app\":\"" app "\",\"status\":\"" status "\",\"conclusion\":" conclusion ",\"runs\":" runs "}"
    static const struct { const char *suites, *runs, *statuses, *verdict; } cases[] = {
        {ANSWER("0", ""), ANSWER("2", DONE("success") "," DONE("skipped")), ANSWER("0", ""), "pass"},
        {ANSWER("0", ""), ANSWER("0", ""), ANSWER("0", ""), "none"},
        {ANSWER("0", ""), ANSWER("2", DONE("success") "," DONE("cancelled")), ANSWER("0", ""), "fail"},
        {ANSWER("0", ""), ANSWER("1", "{\"name\":\"x\",\"status\":\"in_progress\",\"conclusion\":null}"), ANSWER("0", ""), "pending"},
        {ANSWER("0", ""), ANSWER("150", DONE("success")), ANSWER("0", ""), "pending"},
        {ANSWER("0", ""), ANSWER("1", DONE("success")), ANSWER("1", "{\"name\":\"x\",\"conclusion\":\"error\"}"), "fail"},
        {ANSWER("1", SUITE("other", "queued", "null", "0")), ANSWER("1", DONE("success")), ANSWER("0", ""), "pass"},
        {ANSWER("1", SUITE("github-actions", "queued", "null", "0")), ANSWER("1", DONE("success")), ANSWER("0", ""), "pending"},
        {ANSWER("2", SUITE("other", "queued", "null", "0")), ANSWER("1", DONE("success")), ANSWER("0", ""), "pending"},
        {ANSWER("1", SUITE("github-actions", "completed", "\"startup_failure\"", "0")), ANSWER("1", DONE("success")), ANSWER("0", ""), "fail"},
        {ANSWER("0", ""), NULL, ANSWER("0", ""), "unread"}, {NULL, ANSWER("1", DONE("success")), ANSWER("0", ""), "unread"}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        json_object *suites = cases[i].suites ? f_parse(cases[i].suites) : NULL, *runs = cases[i].runs ? f_parse(cases[i].runs) : NULL, *statuses = f_parse(cases[i].statuses);
        json_object *verdict = plan_checks_verdict("c", suites, runs, statuses);
        if (strcmp(f_string(verdict, "verdict"), cases[i].verdict)) fprintf(stderr, "case %zu: %s\n", i, json_object_to_json_string(verdict));
        assert(!strcmp(f_string(verdict, "verdict"), cases[i].verdict));
        json_object_put(verdict); json_object_put(suites); json_object_put(runs); json_object_put(statuses);
    }
#undef DONE
#undef ANSWER
#undef SUITE
}
static void review_verdict_cases(void) {
    static const struct { const char *text, *verdict, *reason; } cases[] = {
        {"Fine.\nVERDICT: APPROVE\n", "approve", "Fine."}, {"- **Leaks** memory\n\n**VERDICT: REJECT**\n\n", "reject", "Leaks** memory"},
        {"VERDICT: APPROVE\r\n", "approve", ""}, {"VERDICT: APPROVE\nbut see below", "none", "but see below"},
        {"VERDICT: APPROVE or VERDICT: REJECT", "none", "VERDICT: APPROVE or VERDICT: REJECT"}, {"I approve", "none", "I approve"},
        {"VERDICT: REJECT\nVERDICT: APPROVE", "approve", ""}, {"verdict: approve", "none", "verdict: approve"}, {"", "none", ""}, {"\n---\n", "none", ""}};
    char reason[16], wide[] = "aaaaaaaaaaaaaa\xc3\xa9";
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char full[128];
        assert(!strcmp(plan_review_verdict(cases[i].text, full, sizeof(full)), cases[i].verdict));
        if (strcmp(full, cases[i].reason)) { fprintf(stderr, "case %zu: %s\n", i, full); assert(false); }
    }
    /* A long reason is cut between characters. */
    (void)plan_review_verdict(wide, reason, sizeof(reason));
    assert(!strcmp(reason, "aaaaaaaaaaaaaa"));
}
static void parallel_simple_cases(void) {
    json_object *policy = simple_policy(), *limits = f_field(policy, "envelope"), *draft, *plan, *merge;
    json_object_object_add(limits, "parallelism", json_object_new_int(4));
    json_object_object_add(limits, "timeout_seconds", json_object_new_int(14400));
    plan = lowered_ok(parallel_draft(NULL, 0), policy);
    merge = plan_find(f_field(plan, "steps"), "combine");
    assert(json_object_get_int(f_field(f_field(plan, "envelope"), "parallelism")) == 3 &&
           json_object_get_int(f_field(f_field(plan, "envelope"), "max_heads")) == 3);
    assert(!strcmp(plan_result_head(plan), "search") && !strcmp(f_string(f_field(merge, "args"), "head"), "search"));
    /* The validator holds a hand-written merge step to the same rules. */
    json_object_object_add(f_field(merge, "args"), "merge", f_parse_value("[\"ui\",\"check\"]"));
    expect(plan, policy, "invalid_merge");
    json_object_put(plan);
    /* The policy's own limit wins, and one branch leaves nothing to run beside it. */
    json_object_object_add(limits, "parallelism", json_object_new_int(1));
    plan = lowered_ok(parallel_draft(NULL, 0), policy);
    assert(json_object_get_int(f_field(f_field(plan, "envelope"), "parallelism")) == 1);
    json_object_put(plan);
    json_object_object_add(limits, "parallelism", json_object_new_int(4));
    /* Accepted: a later step on the worker branch, and a command on another branch. */
    json_object_put(lowered_ok(parallel_draft("{\"id\":\"polish\",\"agent\":\"C\"}", 3), policy));
    json_object_put(lowered_ok(parallel_draft("{\"id\":\"try\",\"branch\":\"s-api\",\"run\":[\"make\",\"test\"]}", 1), policy));
    /* A branch step cannot count on work its branch does not have. */
    refuse_parallel("{\"id\":\"late\",\"branch\":\"s-api\",\"agent\":\"C\",\"needs\":[\"combine\"]}", 3, policy, "unmerged_dependency");
    refuse_parallel("{\"id\":\"early\",\"agent\":\"C\"}", 2, policy, "unmerged_dependency");
    /* Work that no merge brings along would silently not land. */
    refuse_parallel("{\"id\":\"docs\",\"branch\":\"s-docs\",\"agent\":\"C\"}", 2, policy, "unmerged_step");
    refuse_parallel("{\"id\":\"late\",\"branch\":\"s-api\",\"agent\":\"C\"}", 3, policy, "unmerged_step");
    /* Malformed merges and branches. */
    draft = parallel_draft(NULL, 0); simple_step_set(draft, 2, "merge", "[\"api\",\"api\"]"); expect_simple(draft, policy, "invalid_step");
    draft = parallel_draft(NULL, 0); simple_step_set(draft, 2, "merge", "[]"); expect_simple(draft, policy, "invalid_step");
    draft = parallel_draft(NULL, 0); simple_step_set(draft, 2, "merge", "[\"api\",\"nobody\"]"); expect_simple(draft, policy, "invalid_merge");
    draft = parallel_draft(NULL, 0); simple_step_set(draft, 2, "branch", "\"s-api\""); expect_simple(draft, policy, "invalid_step");
    draft = parallel_draft(NULL, 0); simple_step_set(draft, 0, "branch", "\"search\""); expect_simple(draft, policy, "invalid_step");
    draft = parallel_draft(NULL, 0); simple_step_set(draft, 3, "branch", "\"s-api\""); expect_simple(draft, policy, "invalid_verification");
    json_object_put(policy);
}
