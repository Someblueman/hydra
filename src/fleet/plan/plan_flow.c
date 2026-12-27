#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_rounds.h"
#include "fleet/review_result.h"
#include "fleet/task/task.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The short planning flow's native helpers: checking a draft against the
 * project policy, the project policy itself, and the result review as text.
 * Each borrows argv and returns caller-owned JSON, or prints and returns NULL. */

static json_object *check_result(json_object *errors, const char *id) {
    json_object *data = json_object_new_object(), *result;
    json_object_object_add(data, "diagnostics", json_object_get(errors));
    if (id) f_string_add(data, "plan", id);
    result = f_success("workflow plan check", data);
    json_object_object_add(result, "ok", json_object_new_boolean(json_object_array_length(errors) == 0));
    if (json_object_array_length(errors)) {
        json_object *error = json_object_new_object();
        f_string_add(error, "code", "invalid_plan");
        f_string_add(error, "message", "the plan does not pass the plan policy; see data.diagnostics");
        f_string_add(error, "recovery", "fix each listed problem in the draft and publish it again");
        json_object_object_add(result, "error", error);
    }
    return result;
}

/* check <draft> <policy> [--assets-dir <dir>]: the shape, policy, graph and
 * asset checks of validation, without binding a source checkout. */
json_object *plan_check_cli(int argc, char **argv) {
    json_object *draft = plan_read(argv[1]), *policy = plan_read(argv[2]), *errors = json_object_new_array();
    json_object *lowered = NULL, *assets = NULL, *result;
    const char *directory = argc == 5 && !strcmp(argv[3], "--assets-dir") ? argv[4] : NULL;
    if (argc != 3 && !directory) plan_error(errors, "$", "invalid_arguments", "use check <draft.json> <policy.json> [--assets-dir <dir>]");
    else if (!draft || !policy) plan_error(errors, "$", "invalid_json", "expected bounded UTF-8 JSON objects without duplicate members");
    else if ((lowered = plan_lowered(draft, policy, errors))) {
        assets = plan_assets_load(lowered, directory, errors);
        if (!json_object_array_length(errors)) (void)plan_validate(lowered, policy, errors);
    }
    result = check_result(errors, f_string(lowered, "id"));
    json_object_put(assets); json_object_put(lowered); json_object_put(draft); json_object_put(policy); json_object_put(errors);
    return result;
}

static bool policy_shape(json_object *policy) {
    const char *const keys[] = {"schema_version", "envelope", "agent", "review", "rounds", "protected", "push", NULL};
    return policy && task_keys(policy, keys) && f_number_is(policy, "schema_version", 1) &&
        json_object_is_type(f_field(f_field(policy, "envelope"), "tools"), json_type_array);
}
/* A tool is one word: letters, digits and . _ + : - only. */
static bool tool_name(const char *tool) {
    size_t n = tool ? strlen(tool) : 0;
    if (!n || n > 64) return false;
    for (size_t i = 0; i < n; i++)
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+:-", tool[i])) return false;
    return true;
}
static void tools_remove(json_object *tools, const char *tool) {
    for (size_t i = json_object_array_length(tools); i > 0; i--)
        if (!strcmp(f_text(json_object_array_get_idx(tools, i - 1)), tool)) json_object_array_del_idx(tools, i - 1, 1);
}
static json_object *policy_print(json_object *policy) {
    puts(json_object_to_json_string_ext(policy, JSON_C_TO_STRING_PLAIN));
    return NULL;
}

static void policy_allow(json_object *policy, const char *profile) {
    json_object *tools = f_field(f_field(policy, "envelope"), "tools");
    char tool[80];
    if (snprintf(tool, sizeof(tool), "profile:%s", profile) < (int)sizeof(tool) && !plan_has(tools, tool))
        json_object_array_add(tools, json_object_new_string(tool));
}
/* policy-for <policy.json> <profile|-> [<profile|->]: the policy a planning
 * head plans under, which also authorizes that head's own agent profile and
 * the user's default for steps. The latter does the steps that name no agent,
 * unless it reviews: a reviewer never writes. */
json_object *plan_policy_for_cli(int argc, char **argv) {
    json_object *policy = argc == 3 || argc == 4 ? plan_read(argv[1]) : NULL, *result;
    const char *steps = argc == 4 && plan_id(argv[3]) ? argv[3] : NULL;
    if (!policy_shape(policy)) { json_object_put(policy); return plan_failure("workflow plan policy", "invalid_policy", "the plan policy is not a schema 1 policy with an envelope", "reset it with hydra plan policy --reset"); }
    if (plan_id(argv[2])) policy_allow(policy, argv[2]);
    if (steps && (!f_string(policy, "review") || strcmp(f_string(policy, "review"), steps))) {
        policy_allow(policy, steps); json_object_object_del(policy, "agent"); f_string_add(policy, "agent", steps);
    }
    result = policy_print(policy);
    json_object_put(policy);
    return result;
}

/* policy-tool <policy.json> allow|remove <tool>: the edited policy. */
json_object *plan_policy_tool_cli(int argc, char **argv) {
    json_object *policy = argc == 4 ? plan_read(argv[1]) : NULL, *tools, *result;
    bool allow = argc == 4 && !strcmp(argv[2], "allow");
    if (!policy_shape(policy) || (!allow && strcmp(argv[2], "remove")) || !tool_name(argv[3])) {
        json_object_put(policy);
        return plan_failure("workflow plan policy", "invalid_arguments", "a tool is one word of letters, digits and . _ + : -, such as npm or profile:claude",
                            "run hydra plan policy --allow-tool <tool> or --remove-tool <tool>");
    }
    tools = f_field(f_field(policy, "envelope"), "tools");
    tools_remove(tools, argv[3]);
    if (allow) json_object_array_add(tools, json_object_new_string(argv[3]));
    result = policy_print(policy);
    json_object_put(policy);
    return result;
}

/* policy-review <policy.json> <profile|off>: the edited policy. Requiring a
 * reviewer also allows its profile. */
json_object *plan_policy_review_cli(int argc, char **argv) {
    json_object *policy = argc == 3 ? plan_read(argv[1]) : NULL, *tools, *result;
    char tool[80];
    if (!policy_shape(policy) || !plan_id(argv[2])) {
        json_object_put(policy);
        return plan_failure("workflow plan policy", "invalid_arguments", "name an agent profile, such as claude, or off", "run hydra plan policy --review <profile>");
    }
    tools = f_field(f_field(policy, "envelope"), "tools");
    if (f_string(policy, "review")) {
        (void)snprintf(tool, sizeof(tool), "profile:%.64s", f_string(policy, "review")); tools_remove(tools, tool);
        json_object_object_del(policy, "review");
    }
    if (strcmp(argv[2], "off")) {
        (void)snprintf(tool, sizeof(tool), "profile:%.64s", argv[2]); tools_remove(tools, tool);
        json_object_array_add(tools, json_object_new_string(tool));
        f_string_add(policy, "review", argv[2]);
    }
    result = policy_print(policy);
    json_object_put(policy);
    return result;
}

/* policy-protect <policy.json> add|remove <path>: the edited policy. */
json_object *plan_policy_protect_cli(int argc, char **argv) {
    json_object *policy = argc == 4 ? plan_read(argv[1]) : NULL, *paths, *result;
    bool shape = policy_shape(policy);
    if (!shape) { json_object_put(policy); return plan_failure("workflow plan policy", "invalid_policy", "the plan policy is not a schema 1 policy with an envelope", "reset it with hydra plan policy --reset"); }
    paths = f_field(policy, "protected") ? json_object_get(f_field(policy, "protected")) : json_object_new_array();
    tools_remove(paths, argv[3]);
    if (!strcmp(argv[2], "add")) json_object_array_add(paths, json_object_new_string(argv[3]));
    if (json_object_array_length(paths) && !plan_protect_paths(paths)) {
        json_object_put(paths); json_object_put(policy);
        return plan_failure("workflow plan policy", "invalid_arguments", "a protected path is a file, a directory or a pattern such as *.sql inside the repository, at most 200 bytes; a project has at most 32",
                            "run hydra plan policy --protect <path>");
    }
    json_object_object_del(policy, "protected");
    if (json_object_array_length(paths)) json_object_object_add(policy, "protected", paths);
    else json_object_put(paths);
    result = policy_print(policy);
    json_object_put(policy);
    return result;
}

static bool policy_limit(json_object *policy, const char *name, const char *text, char *message, size_t size) {
    static const struct { const char *name, *field; long most, unit; } limits[] = {
        {"steps", "parallelism", 16, 1}, {"minutes", "timeout_seconds", 1440, 60}, {"heads", "max_heads", 64, 1}};
    char *end = NULL;
    long value = text[0] >= '1' && text[0] <= '9' ? strtol(text, &end, 10) : 0;
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); i++) {
        if (strcmp(name, limits[i].name)) continue;
        (void)snprintf(message, size, "the number of %s is a whole number from 1 to %ld", limits[i].name, limits[i].most);
        if (value < 1 || value > limits[i].most || *end) return false;
        f_int_add(f_field(policy, "envelope"), limits[i].field, value * limits[i].unit);
        return true;
    }
    return false;
}
/* policy-limit <policy.json> (steps|minutes|heads <n>)...: the edited policy. */
json_object *plan_policy_limit_cli(int argc, char **argv) {
    json_object *policy = argc >= 4 && argc % 2 == 0 ? plan_read(argv[1]) : NULL, *result = NULL;
    char message[128] = "name a limit and a number";
    bool valid = policy_shape(policy);
    for (int i = 2; valid && i < argc; i += 2) valid = policy_limit(policy, argv[i], argv[i + 1], message, sizeof(message));
    if (valid) result = policy_print(policy);
    json_object_put(policy);
    return valid ? result : plan_failure("workflow plan policy", "invalid_arguments", message, "run hydra plan policy --steps, --minutes or --heads <n>");
}

static void list_line(const char *label, json_object *items, const char *empty) {
    printf("  %s: ", label);
    for (size_t i = 0; i < json_object_array_length(items); i++) printf("%s%s", i ? ", " : "", f_text(json_object_array_get_idx(items, i)));
    printf("%s\n", json_object_array_length(items) ? "" : empty);
}
static void writes_line(json_object *writes) {
    if (json_object_array_length(writes) == 1 && !strcmp(f_text(json_object_array_get_idx(writes, 0)), "@spawned:*"))
        puts("  Changes: only inside the branches a plan creates; your checkout and existing branches are never written");
    else list_line("Changes allowed in", writes, "nothing");
}
static void rounds_line(int64_t rounds) {
    if (rounds) printf("  Rejected work: goes back to its author at most %lld time%s, then you are asked\n", (long long)rounds, rounds == 1 ? "" : "s");
    else puts("  Rejected work: you are asked at once");
}
/* policy-text <policy.json>: the policy in words. */
json_object *plan_policy_text_cli(int argc, char **argv) {
    json_object *policy = argc == 2 ? plan_read(argv[1]) : NULL, *env = f_field(policy, "envelope");
    int64_t seconds = json_object_get_int64(f_field(env, "timeout_seconds"));
    if (!policy_shape(policy)) { json_object_put(policy); return plan_failure("workflow plan policy", "invalid_policy", "the plan policy is not a schema 1 policy with an envelope", "reset it with hydra plan policy --reset"); }
    list_line("Tools", f_field(env, "tools"), "none");
    puts("  Agents: the planning head's own agent profile, plus any profile:<name> listed above");
    if (f_string(policy, "review")) printf("  Review: %s reviews what every plan lands; you are asked unless it approves\n", f_string(policy, "review"));
    else puts("  Review: only where a plan has a review step");
    rounds_line(plan_rounds_allowed(policy));
    if (f_field(policy, "protected")) list_line("Protected, so you are asked before a change to them can land", f_field(policy, "protected"), "nothing");
    if (f_string(policy, "push")) printf("  Push: a plan may push its result to %s on origin, as you approved it\n", f_string(policy, "push"));
    else puts("  Push: not allowed");
    writes_line(f_field(env, "writes"));
    printf("  Time: at most %lld minute%s per plan, summed over its steps\n", (long long)((seconds + 59) / 60), seconds > 60 ? "s" : "");
    printf("  Heads: at most %d; steps at a time: %d; retries: none; repairs: %d\n", json_object_get_int(f_field(env, "max_heads")),
           json_object_get_int(f_field(env, "parallelism")), json_object_get_int(f_field(env, "repair_budget")));
    printf("  Artifacts: at most %lld KiB; free disk needed: %d MiB\n", (long long)(json_object_get_int64(f_field(env, "artifact_bytes")) / 1024),
           json_object_get_int(f_field(env, "disk_mb")));
    json_object_put(policy);
    return NULL;
}

static void policy_rows(const char *key, json_object *items) {
    for (size_t i = 0; items && i < json_object_array_length(items); i++) printf("L\t%s\t%s\n", key, f_text(json_object_array_get_idx(items, i)));
}
/* policy-rows <policy.json>: the policy as the rows the control centre's
 * Settings screen reads, "V<TAB>name<TAB>value" and "L<TAB>list<TAB>entry". */
json_object *plan_policy_rows_cli(int argc, char **argv) {
    json_object *policy = argc == 2 ? plan_read(argv[1]) : NULL, *env = f_field(policy, "envelope");
    if (!policy_shape(policy)) { json_object_put(policy); return plan_failure("workflow plan policy", "invalid_policy", "the plan policy is not a schema 1 policy with an envelope", "reset it with hydra plan policy --reset"); }
    printf("V\tplan.steps\t%lld\n", (long long)json_object_get_int64(f_field(env, "parallelism")));
    printf("V\tplan.minutes\t%lld\n", (long long)((json_object_get_int64(f_field(env, "timeout_seconds")) + 59) / 60));
    printf("V\tplan.heads\t%lld\n", (long long)json_object_get_int64(f_field(env, "max_heads")));
    printf("V\tplan.rounds\t%lld\n", (long long)plan_rounds_allowed(policy));
    printf("V\tplan.review\t%s\n", f_string(policy, "review") ? f_string(policy, "review") : "");
    printf("V\tplan.push\t%s\n", f_string(policy, "push") ? f_string(policy, "push") : "");
    policy_rows("plan.tools", f_field(env, "tools"));
    policy_rows("plan.protected", f_field(policy, "protected"));
    json_object_put(policy);
    return NULL;
}

/* detach <stdin-file> <program> [<argument>...]: starts program in a session
 * of its own, with stdin read from the file and stdout and stderr on
 * /dev/null and hangups ignored, and prints its PID. A terminal that closes
 * afterwards cannot signal it, as it would a background job of the shell that
 * started it (whose native helpers would then stop mid-step). */
json_object *plan_detach_cli(int argc, char **argv) {
    int input = argc >= 3 ? open(argv[1], O_RDONLY | O_NOFOLLOW) : -1;
    pid_t pid;
    if (input < 0) return plan_failure("workflow plan detach", "invalid_arguments", "use detach <stdin-file> <program> [<argument>...] with a readable file", "run hydra plan approve");
    pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_WRONLY);
        if (setsid() < 0 || null < 0 || dup2(input, STDIN_FILENO) < 0 || dup2(null, STDOUT_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0) _exit(127);
        (void)signal(SIGHUP, SIG_IGN); (void)signal(SIGINT, SIG_DFL); (void)signal(SIGTERM, SIG_DFL); (void)signal(SIGPIPE, SIG_DFL);
        execvp(argv[2], argv + 2);
        _exit(127);
    }
    close(input);
    if (pid < 0) return plan_failure("workflow plan detach", "spawn_failed", "could not start the detached process", "check the process limit, then approve again");
    printf("%ld\n", (long)pid);
    return NULL;
}

/* verified-commit <run-dir> <branch>: "commit<TAB>plan-id" when the run
 * succeeded, its delivery verifies now, and every command after the last agent
 * step on branch ran on that agent step's commit: the only commit landing
 * accepts as the run's result. */
json_object *plan_verified_commit_cli(int argc, char **argv) {
    char path[F_PATH], commit[65], *state = NULL;
    json_object *delivery = NULL, *compiled = NULL, *result = NULL;
    int bound = -1;
    if (argc != 3) return plan_failure("workflow plan verified-commit", "invalid_arguments", "use verified-commit <run-dir> <branch>", "run hydra land <worker>");
    if (!f_path(path, sizeof(path), argv[1], "state")) state = f_read(path, 64);
    if (state && !strcmp(state, "succeeded\n")) delivery = plan_delivery(argv[1]);
    if (delivery && !f_path(path, sizeof(path), argv[1], "compiled.json")) compiled = plan_read(path);
    if (compiled) bound = plan_head_commit(argv[1], f_field(compiled, "plan"), argv[2], commit);
    if (!delivery)
        result = plan_failure("workflow plan verified-commit", "not_verified", "the run did not succeed with a verified result", "review it with hydra plan review; only a verified result can be landed");
    else if (bound == -2)
        result = plan_failure("workflow plan verified-commit", "checks_elsewhere", "a command on this branch ran on another commit than the agent step left, or a check ran on uncommitted changes", "run the plan again; its checks must run on the committed result");
    else if (bound == -3)
        result = plan_failure("workflow plan verified-commit", "unchecked_commit", "no check of this run covers the last agent step's commit on this branch", "land the branch whose commit a check examined, or run a plan that checks this one");
    else if (bound)
        result = plan_failure("workflow plan verified-commit", "no_commit", "no agent step of this run committed on that branch", "land the branch a plan's agent step worked on");
    else printf("%s\t%s\n", commit, f_string(f_field(compiled, "plan"), "id"));
    free(state); json_object_put(delivery); json_object_put(compiled);
    return result;
}

static void print_line(void *context, const char *line) {
    char *text = strdup(line);
    (void)context;
    if (!text) return;
    plan_clean(text, false); puts(text); free(text);
}

/* review-text <run-dir> <project-dir> [--json]: the result review of a plan run. */
json_object *plan_review_text_cli(int argc, char **argv) {
    json_object *delivery = NULL, *result;
    char path[F_PATH], *state = NULL;
    bool json = argc == 4 && !strcmp(argv[3], "--json");
    if (argc != 3 && !json) return plan_failure("workflow plan review", "invalid_arguments", "use review-text <run-dir> <project-dir> [--json]", "run hydra plan review");
    if (!f_path(path, sizeof(path), argv[1], "state")) state = f_read(path, 64);
    if (state && !strcmp(state, "succeeded\n")) delivery = plan_delivery(argv[1]);
    free(state);
    result = review_result(argv[1], argv[2], delivery);
    json_object_put(delivery);
    if (!result) return plan_failure("workflow plan review", "not_a_plan_run", "this run has no accepted compiled plan", "name a run that hydra plan approve started");
    if (json) return f_success("workflow plan review", result);
    review_result_text(result, print_line, NULL);
    json_object_put(result);
    return NULL;
}
