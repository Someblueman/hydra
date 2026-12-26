#include "fixture.h"

static void headless(json_object *plan) {
    json_object *steps = fx_field(plan, "steps");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        if (!strcmp(f_string(step, "kind"), "spawn"))
            f_string_add(fx_field(step, "args"), "terminal_mode", "headless");
    }
}
/* Reads the fixture NAME and allows it one agent profile. */
static json_object *with_profile(const char *root, const char *name, const char *profile) {
    char path[4096];
    fx_path(path, root, name);
    json_object *value = fx_read(path);
    json_object_array_add(fx_field(fx_field(value, "envelope"), "tools"),
                          json_object_new_string(profile));
    return value;
}
/* The shell's negative cases edit the indented form with sed. */
static void save_indented(const char *path, json_object *value) {
    const char *text = json_object_to_json_string_ext(
        value, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED);
    fx_require(text != NULL, path);
    fx_require(!f_write(path, text, strlen(text), true), path);
    json_object_put(value);
}
/* The base plan with an agent that carries its prompt in the plan itself. */
static void inline_prompt(const char *root, const char *fixture) {
    char path[4096];
    json_object *plan = with_profile(root, "tests/fixtures/plan/plan.json", "profile:codex");
    json_object *args = fx_field(json_object_array_get_idx(fx_field(plan, "steps"), 1), "args");
    json_object_object_del(args, "argv");
    f_string_add(args, "profile", "codex");
    f_string_add(args, "prompt", "Write the delivered report.\nKeep it to one line.");
    f_string_add(args, "result_file", "report");
    json_object *compose = fx_field(fx_field(fx_field(plan, "data"), "steps"), "compose");
    f_string_add(fx_field(fx_field(compose, "outputs"), "report"), "path", "report");
    fx_path(path, fixture, "inline-plan.json");
    save_indented(path, plan);
    fx_path(path, fixture, "inline-policy.json");
    save_indented(path, with_profile(root, "tests/fixtures/plan/policy.json", "profile:codex"));
}
static void adapter(const char *root, const char *fixture) {
    char path[4096];
    json_object *plan = with_profile(root, "tests/fixtures/plan/plan.json", "profile:fixture");
    json_object *policy = with_profile(root, "tests/fixtures/plan/policy.json", "profile:fixture");
    headless(plan);
    json_object *steps = fx_field(plan, "steps");
    json_object_object_add(
        json_object_array_get_idx(steps, 1), "args",
        f_parse("{\"head\":\"plan-smoke\",\"profile\":\"fixture\",\"prompt_input\":\"prompt\","
                "\"result_file\":\"report\",\"timeout\":30}"));
    json_object *data = fx_field(plan, "data");
    json_object_object_add(
        fx_field(data, "inputs"), "prompt",
        f_parse("{\"path\":\"prompt.txt\",\"type\":\"file\",\"max_bytes\":128}"));
    json_object *compose = fx_field(fx_field(data, "steps"), "compose");
    json_object_object_add(compose, "inputs", f_parse("{\"prompt\":{\"input\":\"prompt\"}}"));
    f_string_add(fx_field(fx_field(compose, "outputs"), "report"), "path", "report");
    fx_path(path, fixture, "plan.json");
    fx_save(path, plan);
    fx_path(path, fixture, "policy.json");
    fx_save(path, policy);
    json_object_put(plan);
    json_object_put(policy);
}
static bool derived_plan(const char *mode, const char *root, const char *fixture) {
    if (!strcmp(mode, "adapter-plan")) adapter(root, fixture);
    else if (!strcmp(mode, "inline-plan")) inline_prompt(root, fixture);
    else return false;
    return true;
}
int fx_plan(int argc, char **argv) {
    if (argc == 4 && derived_plan(argv[1], argv[2], argv[3])) return 0;
    if (argc == 3 && !strcmp(argv[1], "headless-plan")) {
        json_object *plan = fx_read(argv[2]);
        headless(plan);
        save_indented(argv[2], plan);
        return 0;
    }
    if (argc == 6 && !strcmp(argv[1], "merge-obligations")) {
        json_object *plan = fx_read(argv[2]);
        json_object_object_add(plan, "obligations", fx_read(argv[3]));
        if (!strcmp(argv[5], "performance"))
            f_string_add(plan, "objective", "Improve performance while preserving text content");
        if (!strcmp(argv[5], "research"))
            f_string_add(plan, "objective", "Report the observed result and its limitations");
        fx_save(argv[4], plan);
        json_object_put(plan);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "terminal-request")) {
        json_object *request = f_parse("{\"protocol\":1,\"action\":\"task\",\"operation\":"
                                       "\"submit\",\"submission_key\":\"terminal-direct\"}");
        json_object_object_add(request, "package", fx_read(argv[2]));
        f_emit(request);
        fx_require(json_object_put(request) == 1, "request ownership");
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "terminal-spec")) {
        json_object *spec = fx_read(argv[2]);
        json_object_object_add(spec, "capabilities", f_parse_value("[\"exec\",\"tmux\"]"));
        json_object *args = f_parse_value("[\"sh\",\"-c\"]");
        json_object_array_add(args,
                              json_object_new_string(
                                  "printf \"executed\\n\" >> \"$HYDRA_HOME/terminal-executions\""));
        json_object_object_add(fx_field(spec, "work"), "argv", args);
        fx_save(argv[3], spec);
        json_object_put(spec);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "verdict")) {
        json_object *value = fx_read(argv[2]);
        const char *verdict = f_string(value, "verdict");
        fx_require(verdict != NULL, "verdict");
        puts(verdict);
        json_object_put(value);
        return 0;
    }
    return 1;
}
