#include "fleet/away/away.h"
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_push.h"
#include "fleet/task/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The readable plan: what runs in what order, the worker's instructions and
 * the commands in full, what may change, the limits in minutes, what counts as
 * done and the text of every script the plan carries. One JSON projection
 * (schema 1, documented in CONTRACTS.md) feeds both the text and the TUI. */

static int64_t minutes(int64_t seconds) { return (seconds + 59) / 60; }

static const char *other_kind(json_object *step, const char *kind) {
    if (f_field(f_field(step, "args"), "merge")) return "merge";
    if (plan_away_step(step)) return "away";
    return kind ? kind : "step";
}
static json_object *step_kind(json_object *step, const char **kind) {
    json_object *args = f_field(step, "args");
    const char *value = f_string(step, "kind");
    if (value && !strcmp(value, "spawn")) *kind = "worker";
    else if (plan_review_gate(step)) *kind = "verdict";
    else if (plan_protect_gate(step)) *kind = "protected";
    else if (plan_checks_gate(step)) *kind = "verdict";
    else if (plan_push_step(step)) *kind = "push";
    else if (plan_checks_step(step)) *kind = "checks";
    else if (plan_human(step)) *kind = "human";
    else if (plan_review_step(step)) *kind = "review";
    else if (f_string(args, "profile")) *kind = "agent";
    else if (f_field(args, "argv")) *kind = "command";
    else *kind = other_kind(step, value);
    return args;
}
/* The whole command, however long: the reader approves what it says. */
static void command_line(json_object *argv, FILE *out) {
    for (size_t i = 0; i < json_object_array_length(argv); i++) {
        const char *arg = f_text(json_object_array_get_idx(argv, i)), *gap = i ? " " : "";
        if (!strncmp(arg, PLAN_INPUT_PREFIX, strlen(PLAN_INPUT_PREFIX)))
            fprintf(out, "%s<script %s>", gap, arg + strlen(PLAN_INPUT_PREFIX));
        else fprintf(out, "%s%s", gap, arg);
    }
}
static json_object *step_checks(json_object *plan, const char *step) {
    json_object *requirements = f_field(plan, "requirements"), *checks = f_field(plan, "checks"), *ids = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(checks); i++) {
        json_object *check = json_object_array_get_idx(checks, i);
        if (strcmp(f_string(check, "step") ? f_string(check, "step") : "", step)) continue;
        for (size_t j = 0; j < json_object_array_length(requirements); j++) {
            json_object *requirement = json_object_array_get_idx(requirements, j);
            const char *owner = f_string(requirement, "check");
            if (owner && !strcmp(owner, f_string(check, "id"))) json_object_array_add(ids, json_object_new_string(f_string(requirement, "id")));
        }
    }
    return ids;
}
static bool headless(json_object *args) {
    const char *mode = f_string(args, "terminal_mode");
    return mode && !strcmp(mode, "headless");
}
static void command_text(json_object *row, json_object *args, const char *head, int64_t limit) {
    char *text = NULL; size_t size = 0;
    FILE *out = open_memstream(&text, &size);
    if (!out) return;
    fputs("Runs ", out);
    command_line(f_field(args, "argv"), out);
    fprintf(out, " on %s, for at most %lld minute%s", head ? head : "the checkout", (long long)limit, limit == 1 ? "" : "s");
    if (!fclose(out)) f_string_add(row, "text", text);
    free(text);
}
/* Names the branches in merge order, since the order decides the result. */
static void merge_text(json_object *row, json_object *args, const char *head, json_object *steps) {
    json_object *merge = f_field(args, "merge");
    char *text = NULL; size_t size = 0;
    FILE *out = open_memstream(&text, &size);
    if (!out) return;
    fputs("Hydra merges ", out);
    for (size_t i = 0; i < json_object_array_length(merge); i++) {
        json_object *source = plan_find(steps, f_text(json_object_array_get_idx(merge, i)));
        fprintf(out, "%s%s", i ? ", then " : "", f_string(f_field(source, "args"), "head"));
    }
    fprintf(out, " into %s; a conflict stops the run", head);
    if (!fclose(out)) f_string_add(row, "text", text);
    free(text);
}
static void human_text(json_object *row, const char *head, const char *question) {
    char text[PLAN_QUESTION_LIMIT + 200];
    (void)f_format(text, sizeof(text), "Hydra stops here and asks you about %s: %s", head, question);
    f_string_add(row, "text", text);
}
static void protected_text(json_object *row, json_object *args) {
    json_object *paths = f_field(args, "protect");
    char *text = NULL; size_t size = 0;
    FILE *out = open_memstream(&text, &size);
    if (!out) return;
    fputs("Hydra stops to ask you if the work changes ", out);
    for (size_t i = 0; i < json_object_array_length(paths); i++) fprintf(out, "%s%s", i ? ", " : "", f_text(json_object_array_get_idx(paths, i)));
    fputs(", and goes on if not", out);
    if (!fclose(out)) f_string_add(row, "text", text);
    free(text);
}
static void review_text(json_object *row, const char *kind, json_object *args, int64_t limit) {
    char text[512];
    if (!strcmp(kind, "verdict"))
        (void)f_format(text, sizeof(text), "Hydra goes on if %s approves, and stops to ask you if not", f_string(args, "review"));
    else
        (void)f_format(text, sizeof(text), "The %s agent reviews the commit of step %s in a checkout of its own, for at most %lld minute%s; it cannot change the work",
                       f_string(args, "profile"), f_string(args, "review"), (long long)limit, limit == 1 ? "" : "s");
    f_string_add(row, "text", text);
}
/* What leaves this machine, and where it goes. */
static void push_text(json_object *row, json_object *args, const char *head, const char *url) {
    char text[2048];
    (void)f_format(text, sizeof(text), "Hydra pushes the last commit of %s to branch %s on origin (%s)%s; it never overwrites other commits there",
                   head, f_string(args, "push"), url ? url : "unknown address",
                   json_object_get_boolean(f_field(args, "pull_request")) ? " and opens a draft pull request with the plan's objective" : "");
    f_string_add(row, "text", text);
    f_string_add(row, "push", f_string(args, "push"));
    json_object_object_add(row, "pull_request", json_object_new_boolean(json_object_get_boolean(f_field(args, "pull_request"))));
}
static void checks_text(json_object *row, const char *kind, json_object *args, int64_t limit) {
    char text[512];
    if (!strcmp(kind, "verdict")) (void)f_format(text, sizeof(text), "Hydra goes on if all checks of the pushed commit are green, and stops to ask you if not");
    else (void)f_format(text, sizeof(text), "Hydra waits for the checks GitHub runs on the commit pushed in step %s, for at most %lld minute%s", f_string(args, "checks"), (long long)limit, limit == 1 ? "" : "s");
    f_string_add(row, "text", text);
}
/* What looks at the work, or asks about it. */
static bool gate_text(json_object *row, const char *kind, json_object *args, int64_t limit) {
    if (f_field(args, "protect")) protected_text(row, args);
    else if (f_field(args, "checks")) checks_text(row, kind, args, limit);
    else if (f_field(args, "review")) review_text(row, kind, args, limit);
    else return false;
    return true;
}
static void step_text(json_object *row, const char *kind, json_object *args, json_object *steps) {
    char text[512];
    const char *head = f_string(args, "head") ? f_string(args, "head") : f_string(args, "branch");
    int64_t limit = minutes(json_object_get_int64(f_field(args, "timeout")));
    if (!strcmp(kind, "command")) { command_text(row, args, head, limit); return; }
    if (!strcmp(kind, "merge")) { merge_text(row, args, head, steps); return; }
    if (!strcmp(kind, "human")) { human_text(row, head, f_string(args, "question")); return; }
    if (gate_text(row, kind, args, limit)) return;
    if (!strcmp(kind, "away")) {
        (void)f_format(text, sizeof(text), "The approved plan runs on %s, and its checked commit comes back to %s", f_string(args, "away"), head);
        f_string_add(row, "text", text);
        return;
    }
    if (!strcmp(kind, "worker"))
        (void)f_format(text, sizeof(text), "Create the worker branch %s%s", head, headless(args) ? " (no terminal)" : "");
    else if (!strcmp(kind, "agent"))
        (void)f_format(text, sizeof(text), "The %s agent works on %s, for at most %lld minute%s%s", f_string(args, "profile"), head,
                       (long long)limit, limit == 1 ? "" : "s", plan_spawns(steps, head) ? "; then Hydra commits what it changed" : "");
    else (void)f_format(text, sizeof(text), "A %s step", kind);
    f_string_add(row, "text", text);
}
/* A step of a review round runs only when it is needed. */
static void condition_text(json_object *row, json_object *args) {
    const char *fixes = f_string(args, "fixes"), *repeats = f_string(args, "repeats"), *format = "Only if %s rejects the work: %s";
    char text[1024];
    if (!fixes && !repeats) return;
    if (repeats) format = f_field(args, "review") ? "Unless %s approved: %s" : "Only if the commit changed since step %s: %s";
    (void)f_format(text, sizeof(text), format, fixes ? fixes : repeats, f_string(row, "text"));
    f_string_add(row, "text", text);
    f_string_add(row, fixes ? "fixes" : "repeats", fixes ? fixes : repeats);
}
static json_object *summary_step(json_object *compiled, json_object *step) {
    static const char *const copied[] = {"question", "protect", "argv", "merge"};
    json_object *plan = f_field(compiled, "plan"), *row = json_object_new_object(), *args;
    const char *kind, *head;
    args = step_kind(step, &kind);
    head = f_string(args, "head") ? f_string(args, "head") : f_string(args, "branch");
    f_string_add(row, "id", f_string(step, "id")); f_string_add(row, "kind", kind);
    if (head) f_string_add(row, "head", head);
    json_object_object_add(row, "needs", json_object_get(f_field(step, "needs")));
    if (f_field(args, "timeout")) f_int_add(row, "minutes", minutes(json_object_get_int64(f_field(args, "timeout"))));
    if (!strcmp(kind, "push")) push_text(row, args, head, f_string(f_field(compiled, "remote"), "url"));
    else step_text(row, kind, args, f_field(plan, "steps"));
    condition_text(row, args);
    if (f_field(args, "review")) f_string_add(row, "review", f_string(args, "review"));
    if (!strcmp(kind, "agent") || !strcmp(kind, "review")) {
        f_string_add(row, "profile", f_string(args, "profile"));
        if (f_string(args, "prompt")) f_string_add(row, "instructions", f_string(args, "prompt"));
        else f_string_add(row, "instructions_input", f_string(args, "prompt_input"));
        json_object_object_add(row, "commits", json_object_new_boolean(!strcmp(kind, "agent") && plan_spawns(f_field(plan, "steps"), head)));
    }
    for (size_t i = 0; i < sizeof(copied) / sizeof(copied[0]); i++)
        if (f_field(args, copied[i])) json_object_object_add(row, copied[i], json_object_get(f_field(args, copied[i])));
    json_object_object_add(row, "checks", step_checks(plan, f_string(step, "id")));
    return row;
}
static json_object *summary_steps(json_object *compiled) {
    json_object *steps = f_field(f_field(compiled, "plan"), "steps"), *rows = json_object_new_array();
    size_t order[PLAN_STEPS], count = plan_order(steps, order);
    for (size_t i = 0; i < count; i++) json_object_array_add(rows, summary_step(compiled, json_object_array_get_idx(steps, order[i])));
    return rows;
}
static json_object *summary_done(json_object *plan) {
    json_object *requirements = f_field(plan, "requirements"), *rows = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(requirements); i++) {
        json_object *requirement = json_object_array_get_idx(requirements, i), *row = json_object_new_object();
        f_string_add(row, "id", f_string(requirement, "id")); f_string_add(row, "criterion", f_string(requirement, "criterion"));
        f_string_add(row, "check", f_string(requirement, "check"));
        json_object_array_add(rows, row);
    }
    return rows;
}
static json_object *summary_checks(json_object *plan) {
    json_object *checks = f_field(plan, "checks"), *rows = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(checks); i++) {
        json_object *check = json_object_array_get_idx(checks, i), *row = json_object_new_object();
        f_string_add(row, "id", f_string(check, "id")); f_string_add(row, "method", f_string(check, "method"));
        f_string_add(row, "step", f_string(check, "step")); f_string_add(row, "definition", f_string(check, "definition"));
        json_object_array_add(rows, row);
    }
    return rows;
}
/* Whether every declared write is a whole head the plan creates. */
static bool spawned_only(json_object *plan) {
    json_object *writes = f_field(f_field(plan, "envelope"), "writes");
    for (size_t i = 0; i < json_object_array_length(writes); i++) {
        const char *scope = f_text(json_object_array_get_idx(writes, i));
        const char *colon = scope ? strchr(scope, ':') : NULL;
        if (!colon || strcmp(colon, ":*") || !plan_scope_spawned(f_field(plan, "steps"), scope)) return false;
    }
    return true;
}
static json_object *summary_changes(json_object *plan) {
    json_object *out = json_object_new_object(), *branches = json_object_new_array(), *steps = f_field(plan, "steps");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        const char *kind = f_string(step, "kind"), *branch = f_string(f_field(step, "args"), "branch");
        if (kind && !strcmp(kind, "spawn") && branch) json_object_array_add(branches, json_object_new_string(branch));
    }
    json_object_object_add(out, "branches", branches);
    json_object_object_add(out, "writes", json_object_get(f_field(f_field(plan, "envelope"), "writes")));
    json_object_object_add(out, "only_new_branches", json_object_new_boolean(spawned_only(plan)));
    return out;
}
static json_object *summary_limits(json_object *plan, json_object *policy) {
    json_object *env = f_field(plan, "envelope"), *allowed = f_field(policy, "envelope"), *out = json_object_new_object(), *granted = json_object_new_object();
    f_int_add(out, "minutes", minutes(json_object_get_int64(f_field(env, "timeout_seconds"))));
    f_int_add(out, "heads", json_object_get_int64(f_field(env, "max_heads")));
    f_int_add(out, "parallel_steps", json_object_get_int64(f_field(env, "parallelism")));
    f_int_add(out, "retries", 0); f_int_add(out, "repairs", json_object_get_int64(f_field(env, "repair_budget")));
    json_object_object_add(out, "tools", json_object_get(f_field(env, "tools")));
    json_object_object_add(granted, "tools", json_object_get(f_field(allowed, "tools")));
    json_object_object_add(granted, "writes", json_object_get(f_field(allowed, "writes")));
    f_int_add(granted, "minutes", minutes(json_object_get_int64(f_field(allowed, "timeout_seconds"))));
    f_int_add(granted, "heads", json_object_get_int64(f_field(allowed, "max_heads")));
    json_object_object_add(out, "policy", granted);
    return out;
}
/* Scripts and other files the plan carries, with their text, and repository
 * files it reads. Inline agent instructions appear with their step instead. */
static void summary_inputs(json_object *compiled, json_object *out) {
    json_object *inputs = f_field(f_field(compiled, "data"), "inputs"), *scripts = json_object_new_array(), *files = json_object_new_array();
    json_object_object_foreach(inputs, name, declaration) {
        const char *path = f_string(declaration, "path"), *origin = f_string(declaration, "source");
        json_object *row = json_object_new_object();
        f_string_add(row, "name", name); f_string_add(row, "path", path);
        if (origin && !strcmp(origin, "bundle") && path && !strncmp(path, "prompts/", 8)) { json_object_put(row); continue; }
        if (origin && !strcmp(origin, "bundle") && path && !strncmp(path, "assets/", 7))
            f_string_add(row, "text", f_string(f_field(compiled, "assets"), path + 7));
        json_object_array_add(origin && !strcmp(origin, "bundle") ? scripts : files, row);
    }
    json_object_object_add(out, "scripts", scripts);
    json_object_object_add(out, "repository_files", files);
}

json_object *plan_summary(json_object *compiled) {
    json_object *plan = f_field(compiled, "plan"), *errors = json_object_new_array(), *out = NULL;
    char digest[65];
    if (!f_number_is(compiled, "schema_version", 1) || !f_string(compiled, "compiler") || strcmp(f_string(compiled, "compiler"), PLAN_COMPILER) ||
        plan_validate(plan, f_field(compiled, "policy"), errors) || plan_digest(compiled, digest)) goto done;
    out = json_object_new_object();
    f_int_add(out, "schema_version", 1);
    f_string_add(out, "plan", f_string(plan, "id")); f_string_add(out, "objective", f_string(plan, "objective"));
    f_string_add(out, "sha256", digest);
    if (away_host(plan)) f_string_add(out, "host", away_host(plan));
    json_object_object_add(out, "questions", json_object_get(f_field(plan, "questions")));
    json_object_object_add(out, "context", json_object_get(f_field(plan, "context")));
    json_object_object_add(out, "steps", summary_steps(compiled));
    json_object_object_add(out, "done_when", summary_done(plan));
    json_object_object_add(out, "checks", summary_checks(plan));
    json_object_object_add(out, "changes", summary_changes(plan));
    json_object_object_add(out, "limits", summary_limits(plan, f_field(compiled, "policy")));
    summary_inputs(compiled, out);
done:
    json_object_put(errors);
    return out;
}

/* Text, one line per call; continuation lines of multi-line text are indented. */
static void block(const char *prefix, const char *text) {
    while (text && *text) {
        size_t length = strcspn(text, "\n");
        printf("%s%.*s\n", prefix, (int)length, text);
        text += length + (text[length] == '\n');
    }
}
static void join(json_object *items, const char *separator) {
    for (size_t i = 0; i < json_object_array_length(items); i++) printf("%s%s", i ? separator : "", f_text(json_object_array_get_idx(items, i)));
}
static void text_steps(json_object *summary) {
    json_object *steps = f_field(summary, "steps");
    puts("\nWhat runs, in order:");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i), *checks = f_field(step, "checks");
        printf("  %zu. %s: %s\n", i + 1, f_string(step, "id"), f_string(step, "text"));
        if (f_string(step, "instructions")) { puts("     Instructions:"); block("       | ", f_string(step, "instructions")); }
        if (f_string(step, "instructions_input")) printf("     Instructions: the plan's input %s\n", f_string(step, "instructions_input"));
        if (json_object_array_length(checks)) { printf("     Checks: "); join(checks, ", "); putchar('\n'); }
    }
}
static void text_done(json_object *summary) {
    json_object *done = f_field(summary, "done_when"), *checks = f_field(summary, "checks");
    puts("\nDone when:");
    for (size_t i = 0; i < json_object_array_length(done); i++) {
        json_object *row = json_object_array_get_idx(done, i);
        printf("  %s  %s  (checked by %s)\n", f_string(row, "id"), f_string(row, "criterion"), f_string(row, "check"));
    }
    for (size_t i = 0; i < json_object_array_length(checks); i++) {
        json_object *check = json_object_array_get_idx(checks, i);
        const char *method = f_string(check, "method");
        if (!strcmp(method, "command")) printf("  Check %s passes when %s; Hydra records that itself.\n", f_string(check, "id"), f_string(check, "definition"));
        else printf("  Check %s (%s, its own report): %s\n", f_string(check, "id"), method, f_string(check, "definition"));
    }
}
static bool asks_user(json_object *steps) {
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        const char *kind = f_string(json_object_array_get_idx(steps, i), "kind");
        if (!strcmp(kind, "human") || !strcmp(kind, "verdict") || !strcmp(kind, "protected")) return true;
    }
    return false;
}
/* Which other computer gets the code. */
static void text_host(const char *host) {
    if (!host) return;
    if (!strcmp(host, AWAY_ANY)) puts("Computer: one of yours that is free, or this one when none is. The project's commits go there, and the checked commit comes back.");
    else printf("Computer: %s. The project's commits go there, and the checked commit comes back.\n", host);
}
static void text_changes(json_object *summary) {
    json_object *changes = f_field(summary, "changes"), *limits = f_field(summary, "limits"), *policy = f_field(limits, "policy");
    if (json_object_get_boolean(f_field(changes, "only_new_branches")) && json_object_array_length(f_field(changes, "branches"))) {
        printf("\nChanges: only %s ", json_object_array_length(f_field(changes, "branches")) == 1 ? "branch" : "branches");
        join(f_field(changes, "branches"), ", ");
        puts(", which this plan creates. Your checkout and other branches are not touched.");
    } else { printf("\nChanges allowed in: "); join(f_field(changes, "writes"), ", "); putchar('\n'); }
    text_host(f_string(summary, "host"));
    printf("Limits: at most %lld minute%s in total; %lld head%s; %lld step%s at a time; no retries%s\n",
           (long long)json_object_get_int64(f_field(limits, "minutes")), json_object_get_int64(f_field(limits, "minutes")) == 1 ? "" : "s",
           (long long)json_object_get_int64(f_field(limits, "heads")), json_object_get_int64(f_field(limits, "heads")) == 1 ? "" : "s",
           (long long)json_object_get_int64(f_field(limits, "parallel_steps")), json_object_get_int64(f_field(limits, "parallel_steps")) == 1 ? "" : "s",
           asks_user(f_field(summary, "steps")) ? "; waiting for your answer does not count" : "");
    printf("Tools it uses: "); join(f_field(limits, "tools"), ", ");
    printf("\nPolicy (bound to this approval): tools "); join(f_field(policy, "tools"), ", ");
    printf("; at most %lld minutes and %lld heads per plan\n", (long long)json_object_get_int64(f_field(policy, "minutes")),
           (long long)json_object_get_int64(f_field(policy, "heads")));
}
static void text_inputs(json_object *summary) {
    json_object *scripts = f_field(summary, "scripts"), *files = f_field(summary, "repository_files");
    for (size_t i = 0; i < json_object_array_length(scripts); i++) {
        json_object *row = json_object_array_get_idx(scripts, i);
        printf("%sScript %s, carried by this plan and run as written:\n", i ? "" : "\n", f_string(row, "name"));
        block("  | ", f_string(row, "text"));
    }
    if (json_object_array_length(files)) {
        printf("%sRepository files it reads: ", json_object_array_length(scripts) ? "" : "\n");
        for (size_t i = 0; i < json_object_array_length(files); i++) printf("%s%s", i ? ", " : "", f_string(json_object_array_get_idx(files, i), "path"));
        putchar('\n');
    }
}
void plan_summary_text(json_object *raw) {
    json_object *summary = plan_printable(raw), *questions = f_field(summary, "questions");
    printf("Plan %s\n", f_string(summary, "plan"));
    block("", f_string(summary, "objective"));
    if (json_object_array_length(questions)) { puts("\nOpen questions (resolve them before approving):"); for (size_t i = 0; i < json_object_array_length(questions); i++) block("  - ", f_text(json_object_array_get_idx(questions, i))); }
    text_steps(summary);
    text_done(summary);
    text_changes(summary);
    text_inputs(summary);
    printf("\nPlan fingerprint %.12s (the approval binds exactly this compiled plan)\n", f_string(summary, "sha256"));
    json_object_put(summary);
}

/* summary <compiled.json> [--json]: the readable plan. */
json_object *plan_summary_cli(int argc, char **argv) {
    json_object *compiled = argc >= 2 ? plan_read(argv[1]) : NULL, *summary = plan_summary(compiled);
    bool json = argc == 3 && !strcmp(argv[2], "--json");
    json_object_put(compiled);
    if ((argc != 2 && !json) || !summary) {
        json_object_put(summary);
        return plan_failure("workflow plan summary", "invalid_or_stale_plan", "the compiled artifact is not a supported plan compilation", "pass the file workflow plan compile wrote");
    }
    if (json) return f_success("workflow plan summary", summary);
    plan_summary_text(summary);
    json_object_put(summary);
    return NULL;
}
