#include "fleet/plan/plan.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_push.h"
#include "fleet/plan/plan_rounds.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/task/task.h"
#include <stdlib.h>
#include <string.h>

/* The project's plan policy: what plans may do without asking again. */

static bool policy_shape(json_object *policy) {
    const char *const keys[] = {"schema_version", "envelope", "agent", "review", "rounds", "protected", "push", NULL};
    return policy && task_keys(policy, keys) && f_number_is(policy, "schema_version", 1) &&
        json_object_is_type(f_field(f_field(policy, "envelope"), "tools"), json_type_array);
}

/* --- one head's --- */

static void policy_allow(json_object *policy, const char *profile) {
    json_object *tools = f_field(f_field(policy, "envelope"), "tools");
    char tool[80];
    if (snprintf(tool, sizeof(tool), "profile:%s", profile) < (int)sizeof(tool) && !plan_has(tools, tool))
        json_object_array_add(tools, json_object_new_string(tool));
}
/* The latter does the steps that name no agent, unless it reviews: a reviewer
 * never writes. */
json_object *plan_policy_for(const char *file, const char *profile, const char *steps) {
    json_object *policy = plan_read(file);
    if (!policy_shape(policy)) { json_object_put(policy); return NULL; }
    if (plan_id(profile)) policy_allow(policy, profile);
    if (plan_id(steps) && (!f_string(policy, "review") || strcmp(f_string(policy, "review"), steps))) {
        policy_allow(policy, steps); json_object_object_del(policy, "agent"); f_string_add(policy, "agent", steps);
    }
    return policy;
}


/* --- changing it --- */

static json_object *refuse(const char *message, const char *recovery) { return plan_failure("workflow plan policy", "invalid_arguments", message, recovery); }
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
static json_object *edit_tool(json_object *policy, const char *option, const char *tool) {
    json_object *tools = f_field(f_field(policy, "envelope"), "tools");
    if (!tool_name(tool)) return refuse("a tool is one word of letters, digits and . _ + : -, such as npm or profile:claude", "run hydra plan policy --allow-tool <tool> or --remove-tool <tool>");
    tools_remove(tools, tool);
    if (!strcmp(option, "allow-tool")) json_object_array_add(tools, json_object_new_string(tool));
    return NULL;
}
#define LIMIT_RULE "a limit is a whole number: 1 to 16 steps, 1 to 1440 minutes, 1 to 64 heads"
static json_object *edit_limit(json_object *policy, const char *name, const char *text) {
    static const struct { const char *name, *field; long most, unit; } limits[] = {
        {"steps", "parallelism", 16, 1}, {"minutes", "timeout_seconds", 1440, 60}, {"heads", "max_heads", 64, 1}};
    char *end = NULL;
    long value = text[0] >= '1' && text[0] <= '9' ? strtol(text, &end, 10) : 0;
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); i++) {
        if (strcmp(name, limits[i].name)) continue;
        if (value < 1 || value > limits[i].most || *end) break;
        f_int_add(f_field(policy, "envelope"), limits[i].field, value * limits[i].unit);
        return NULL;
    }
    return refuse(LIMIT_RULE, "run hydra plan policy --steps, --minutes or --heads <n>");
}
/* Requiring a reviewer also allows its profile. */
static json_object *edit_review(json_object *policy, const char *option, const char *profile) {
    json_object *tools = f_field(f_field(policy, "envelope"), "tools"); char tool[80];
    (void)option;
    if (!plan_id(profile)) return refuse("name an agent profile, such as claude, or off", "run hydra plan policy --review <profile>");
    if (f_string(policy, "review")) {
        if (!f_format(tool, sizeof(tool), "profile:%s", f_string(policy, "review"))) tools_remove(tools, tool);
        json_object_object_del(policy, "review");
    }
    if (!strcmp(profile, "off")) return NULL;
    if (!f_format(tool, sizeof(tool), "profile:%s", profile)) tools_remove(tools, tool);
    policy_allow(policy, profile);
    f_string_add(policy, "review", profile);
    return NULL;
}
static json_object *edit_protect(json_object *policy, const char *option, const char *path) {
    json_object *paths = f_field(policy, "protected") ? json_object_get(f_field(policy, "protected")) : json_object_new_array();
    tools_remove(paths, path);
    if (!strcmp(option, "protect")) json_object_array_add(paths, json_object_new_string(path));
    if (json_object_array_length(paths) && !plan_protect_paths(paths)) {
        json_object_put(paths);
        return refuse("a protected path is a file, a directory or a pattern such as *.sql inside the repository, at most 200 bytes; a project has at most 32",
            "run hydra plan policy --protect <path>");
    }
    json_object_object_del(policy, "protected");
    if (json_object_array_length(paths)) json_object_object_add(policy, "protected", paths); else json_object_put(paths);
    return NULL;
}
static json_object *edit_push(json_object *policy, const char *option, const char *branch) {
    bool off = !strcmp(branch, "off");
    (void)option;
    if (!off && !plan_push_branch(branch, true)) return refuse("name a branch, or a pattern that ends in *, such as 'hydra/*', or off", "run hydra plan policy --push <branch>");
    json_object_object_del(policy, "push");
    if (!off) f_string_add(policy, "push", branch);
    return NULL;
}
static json_object *edit_rounds(json_object *policy, const char *option, const char *rounds) {
    (void)option;
    if (strlen(rounds) != 1 || *rounds < '0' || *rounds > '0' + PLAN_ROUNDS) return refuse("the number of rounds is a whole number from 0 to 5", "run hydra plan policy --rounds <n>");
    f_int_add(policy, "rounds", *rounds - '0');
    return NULL;
}
json_object *plan_policy_edit(json_object *policy, const char *option, const char *value) {
    static const struct { const char *option; json_object *(*edit)(json_object *policy, const char *option, const char *value); } edits[] = {
        {"allow-tool", edit_tool}, {"remove-tool", edit_tool}, {"steps", edit_limit}, {"minutes", edit_limit}, {"heads", edit_limit}, {"review", edit_review},
        {"protect", edit_protect}, {"unprotect", edit_protect}, {"push", edit_push}, {"rounds", edit_rounds}};
    if (!policy_shape(policy)) return plan_failure("workflow plan policy", "invalid_policy", "the plan policy is not a schema 1 policy with an envelope", "reset it with hydra plan policy --reset");
    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); i++) if (!strcmp(option, edits[i].option)) return edits[i].edit(policy, option, value);
    return refuse("the plan policy has no such setting", "run hydra plan --help");
}

/* --- showing it --- */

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
json_object *plan_policy_text(const char *file) {
    json_object *policy = plan_read(file), *env = f_field(policy, "envelope");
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
