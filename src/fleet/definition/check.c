#include "fleet/definition/definition.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>

typedef struct definition_step step_t;
static bool is(const char *text, const char *value) { return !strcmp(text, value); }
static bool given(const step_t *step, size_t arg) { return *step->args[arg] != '\0'; }
static bool refuse_arg(struct definition *definition, const step_t *step, size_t arg, const char *message) {
    struct hydra_text text = {0}; char *part;
    hydra_text_format(&text, ".args.%s", definition_args[arg]);
    part = hydra_text_take(&text);
    (void)definition_refuse_step(definition, step, part ? part : ".args", "%s", message);
    free(part);
    return false;
}
static bool need(struct definition *definition, const step_t *step, size_t arg) {
    struct hydra_text text = {0}; char *message;
    if (given(step, arg)) return true;
    hydra_text_format(&text, "required for %s", step->kind);
    message = hydra_text_take(&text);
    (void)refuse_arg(definition, step, arg, message ? message : "required");
    free(message);
    return false;
}

/* --- finding a step --- */

struct key { const step_t *step; size_t at; };
static int by_id(const void *left, const void *right) {
    const struct key *a = left, *b = right; int order = strcmp(a->step->id, b->step->id);
    return order ? order : (a->at > b->at) - (a->at < b->at);
}
static bool index_steps(struct definition *definition) {
    size_t count = definition->count; struct key *keys = calloc(count + 1, sizeof(*keys));
    definition->by_id = calloc(count + 1, sizeof(*definition->by_id));
    if (keys && definition->by_id) {
        for (size_t i = 0; i < count; i++) keys[i] = (struct key){&definition->steps[i], i};
        qsort(keys, count, sizeof(*keys), by_id);
        for (size_t i = 0; i < count; i++) definition->by_id[i] = keys[i].at;
    }
    if (!keys || !definition->by_id) (void)definition_refuse(definition, "file", "out of memory");
    free(keys);
    return !definition->error;
}
/* The first step whose ID is the length characters at id, or NULL. */
static const step_t *step_named(const struct definition *definition, const char *id, size_t length) {
    size_t low = 0, high = definition->count; const step_t *found;
    while (low < high) {
        size_t middle = low + (high - low) / 2; const char *other = definition->steps[definition->by_id[middle]].id; int order = strncmp(other, id, length);
        if (order < 0) low = middle + 1; else high = middle;
    }
    if (low == definition->count) return NULL;
    found = &definition->steps[definition->by_id[low]];
    return !strncmp(found->id, id, length) && !found->id[length] ? found : NULL;
}

/* --- the kinds of steps --- */

static bool check_spawn(struct definition *definition, const step_t *step) { return need(definition, step, ARG_BRANCH); }
static bool check_head(struct definition *definition, const step_t *step) { return need(definition, step, ARG_HEAD); }
static bool check_message(struct definition *definition, const step_t *step) { return need(definition, step, ARG_HEAD) && need(definition, step, ARG_MESSAGE); }
static bool check_gate(struct definition *definition, const step_t *step) {
    return need(definition, step, ARG_HEAD) && need(definition, step, ARG_NAME) &&
        (given(step, ARG_COMMAND) || given(step, ARG_ARGV) || refuse_arg(definition, step, ARG_COMMAND, "command or argv is required"));
}
static bool check_approve(struct definition *definition, const step_t *step) {
    return need(definition, step, ARG_HEAD) && need(definition, step, ARG_NAME) && need(definition, step, ARG_BY);
}
static bool check_approval_wait(struct definition *definition, const step_t *step) {
    if (!need(definition, step, ARG_HEAD) || !need(definition, step, ARG_NAME)) return false;
    if (step->retry || !is(step->idempotent, "false")) return definition_refuse_step(definition, step, "", "approval waits require retry 0 and idempotent false");
    return !given(step, ARG_BY) || refuse_arg(definition, step, ARG_BY, "approval waits cannot predeclare a decision actor");
}
static bool check_task(struct definition *definition, const step_t *step) {
    if (!need(definition, step, ARG_TASK_INPUT)) return false;
    if (!definition_id(step->args[ARG_TASK_INPUT]) || !*definition->data) return refuse_arg(definition, step, ARG_TASK_INPUT, "requires a named root input and data manifest");
    if (given(step, ARG_SOURCE_STEP) && !definition_id(step->args[ARG_SOURCE_STEP])) return refuse_arg(definition, step, ARG_SOURCE_STEP, "requires a task step ID");
    if (step->retry || !is(step->idempotent, "false")) return definition_refuse_step(definition, step, "", "task reconciliation requires retry 0 and idempotent false");
    for (size_t arg = ARG_HEAD; arg <= ARG_RESUME_FROM; arg++) if (step->has_arg[arg]) return definition_refuse_step(definition, step, ".args", "task steps accept only task_input");
    return !given(step, ARG_ARGV) || definition_refuse_step(definition, step, ".args", "task recipes belong in the bound specification");
}
static bool check_exec(struct definition *definition, const step_t *step) {
    bool command = given(step, ARG_COMMAND) || given(step, ARG_ARGV);
    if (!need(definition, step, ARG_HEAD)) return false;
    if (!given(step, ARG_PROFILE)) return command || refuse_arg(definition, step, ARG_COMMAND, "command, argv, or profile is required");
    if (command) return definition_refuse_step(definition, step, ".args", "profile and command argv are mutually exclusive");
    if (given(step, ARG_PROMPT_FILE) == given(step, ARG_PROMPT_INPUT)) return definition_refuse_step(definition, step, ".args", "profile requires exactly one prompt_file or prompt_input");
    return (!given(step, ARG_PROMPT_INPUT) && !given(step, ARG_RESULT_FILE)) || *definition->data ||
        definition_refuse_step(definition, step, ".args", "named prompts and result files require a data manifest");
}
static const struct kind { const char *name; bool (*check)(struct definition *definition, const step_t *step); } kinds[] = {
    {"spawn", check_spawn}, {"wait", check_head}, {"exec", check_exec}, {"message", check_message}, {"gate", check_gate}, {"approve", check_approve},
    {"approval-wait", check_approval_wait}, {"kill", check_head}, {"task", check_task}, {NULL, NULL}};
static const struct kind *kind_of(const step_t *step) {
    const struct kind *kind = kinds;
    while (kind->name && !is(kind->name, step->kind)) kind++;
    return kind->name ? kind : NULL;
}

/* --- every step --- */

static bool check_fields(struct definition *definition, size_t at) {
    step_t *step = &definition->steps[at]; char number[32];
    if (!*step->id) return !f_format(number, sizeof(number), "steps[%zu].id", at + 1) && definition_refuse(definition, number, "required");
    if (step_named(definition, step->id, strlen(step->id)) != step) return definition_refuse_step(definition, step, ".id", "duplicate ID");
    if (!kind_of(step)) return definition_refuse_step(definition, step, ".kind", "unsupported step kind %s", step->kind);
    if (!step->has[FIELD_RETRY_ON]) step->retry_on = definition_keep(definition, strdup("failure,timeout,interrupted,configuration"));
    if (!*step->idempotent) return definition_refuse_step(definition, step, ".idempotent", "required");
    return !step->retry || is(step->idempotent, "true") || definition_refuse_step(definition, step, ".retry", "non-idempotent steps cannot retry");
}
static bool check_terminal(struct definition *definition, const step_t *step) {
    const char *mode = step->args[ARG_TERMINAL_MODE];
    if (step->has_arg[ARG_TERMINAL_MODE] && (!is(step->kind, "spawn") || (!is(mode, "interactive") && !is(mode, "headless"))))
        return refuse_arg(definition, step, ARG_TERMINAL_MODE, "requires spawn and interactive or headless");
    return !is(mode, "headless") || !given(step, ARG_PROFILE) || refuse_arg(definition, step, ARG_PROFILE, "headless spawn cannot launch an interactive profile; use an exec profile step");
}
static bool check_source(struct definition *definition, const step_t *step) {
    bool task = is(step->kind, "task");
    if (!task && step->has_arg[ARG_SOURCE_STEP]) return refuse_arg(definition, step, ARG_SOURCE_STEP, "requires a task step");
    if (task && given(step, ARG_SOURCE_STEP) && !definition_names(step->needs, step->args[ARG_SOURCE_STEP]))
        return refuse_arg(definition, step, ARG_SOURCE_STEP, "source producer must be a direct dependency");
    return task || !step->has_arg[ARG_TASK_INPUT] || refuse_arg(definition, step, ARG_TASK_INPUT, "requires a task step");
}
static bool check_profile(struct definition *definition, const step_t *step) {
    bool profile = is(step->kind, "exec") && given(step, ARG_PROFILE);
    for (size_t arg = ARG_PROMPT_FILE; arg <= ARG_RESUME_FROM; arg++) if (step->has_arg[arg] && !profile) return refuse_arg(definition, step, arg, "requires an exec profile");
    for (size_t arg = ARG_PROMPT_FILE; arg <= ARG_RESULT_FILE; arg++) if (!definition_path(step->args[arg])) return refuse_arg(definition, step, arg, "must be a safe relative path");
    return true;
}
static bool check_command(struct definition *definition, const step_t *step) {
    if (!given(step, ARG_COMMAND)) return true;
    if (given(step, ARG_ARGV)) return definition_refuse_step(definition, step, ".args", "command and argv are ambiguous");
    return is(step->args[ARG_ALLOW_SHELL], "true") || refuse_arg(definition, step, ARG_ALLOW_SHELL, "must be true for command strings");
}
static bool check_step(struct definition *definition, size_t at) {
    const step_t *step = &definition->steps[at];
    return check_fields(definition, at) && kind_of(step)->check(definition, step) && check_terminal(definition, step) && check_source(definition, step) &&
        check_profile(definition, step) && check_command(definition, step);
}

/* --- how they depend on each other --- */

static bool check_needs(struct definition *definition, const step_t *step) {
    for (const char *at = step->needs; *at; at += strcspn(at, ","), at += *at == ',') {
        size_t length = strcspn(at, ","); const step_t *needed = step_named(definition, at, length);
        if (needed == step) return definition_refuse_step(definition, step, ".needs", "self-dependency");
        if (!needed) return definition_refuse_step(definition, step, ".needs", "missing dependency %.*s", (int)length, at);
    }
    return true;
}
static bool check_resume(struct definition *definition, const step_t *step) {
    const char *from = step->args[ARG_RESUME_FROM]; const step_t *earlier = step_named(definition, from, strlen(from));
    if (!*from) return true;
    return (earlier && is(earlier->kind, "exec") && is(earlier->args[ARG_PROFILE], step->args[ARG_PROFILE]) && is(earlier->args[ARG_HEAD], step->args[ARG_HEAD]) &&
        definition_names(step->needs, from)) || refuse_arg(definition, step, ARG_RESUME_FROM, "must name a direct exec dependency with the same head and profile");
}
/* Puts step after all that it needs, and those in the order they are listed. */
struct walk { struct definition *definition; char *mark; size_t placed; };
static int by_position(const void *left, const void *right) { const size_t a = *(const size_t *)left, b = *(const size_t *)right; return (a > b) - (a < b); }
static size_t *needed_by(const struct definition *definition, const step_t *step, size_t *count) {
    size_t room = 1, *needed; *count = 0;
    for (const char *at = step->needs; *at; at++) room += *at == ',';
    if (!(needed = calloc(room, sizeof(*needed)))) return NULL;
    for (const char *at = step->needs; *at; at += strcspn(at, ","), at += *at == ',') needed[(*count)++] = (size_t)(step_named(definition, at, strcspn(at, ",")) - definition->steps);
    qsort(needed, *count, sizeof(*needed), by_position);
    return needed;
}
static bool place(struct walk *walk, size_t at) {
    struct definition *definition = walk->definition; const step_t *step = &definition->steps[at]; size_t count, *needed; bool good = true;
    if (walk->mark[at] == 1) return definition_refuse_step(definition, step, ".needs", "dependency cycle");
    if (walk->mark[at]) return true;
    walk->mark[at] = 1;
    if (!(needed = needed_by(definition, step, &count))) return definition_refuse(definition, "file", "out of memory");
    for (size_t i = 0; good && i < count; i++) good = place(walk, needed[i]);
    free(needed);
    if (!good) return false;
    walk->mark[at] = 2;
    definition->order[walk->placed++] = at;
    return true;
}
static bool put_in_order(struct definition *definition) {
    struct walk walk = {.definition = definition, .mark = calloc(definition->count + 1, 1)}; bool good;
    definition->order = calloc(definition->count, sizeof(*definition->order));
    good = (walk.mark && definition->order) || definition_refuse(definition, "file", "out of memory");
    for (size_t i = 0; good && i < definition->count; i++) good = place(&walk, i);
    free(walk.mark);
    return good;
}
bool definition_check(struct definition *definition) {
    long spawns = 0; bool good = index_steps(definition); size_t i;
    for (i = 0; good && i < definition->count; i++) { good = check_step(definition, i); spawns += good && is(definition->steps[i].kind, "spawn"); }
    if (good && spawns > definition->max_heads) return definition_refuse(definition, "resources.max_heads", "is smaller than the number of spawn steps");
    for (i = 0; good && i < definition->count; i++) good = check_needs(definition, &definition->steps[i]);
    for (i = 0; good && i < definition->count; i++) good = check_resume(definition, &definition->steps[i]);
    return good && put_in_order(definition);
}
