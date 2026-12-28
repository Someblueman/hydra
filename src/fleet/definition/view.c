#include "fleet/definition/definition.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct definition_step step_t;
static bool is(const char *text, const char *value) { return !strcmp(text, value); }
static const char *or_dash(const char *text) { return *text ? text : "-"; }
static const step_t *placed(const struct definition *definition, size_t at) { return &definition->steps[definition->order[at]]; }

static void print_data(const struct definition *definition, struct hydra_text *out) { if (*definition->data) hydra_text_format(out, "%s\n", definition->data); }
static void print_identity(const struct definition *definition, struct hydra_text *out) { hydra_text_format(out, "%s\n", definition->id); }
static void print_nothing(const struct definition *definition, struct hydra_text *out) { (void)definition; (void)out; }
static void print_terminal(const struct definition *definition, struct hydra_text *out) {
    for (size_t i = 0; i < definition->count; i++) {
        const step_t *step = &definition->steps[i];
        if ((is(step->kind, "spawn") && !is(step->args[ARG_TERMINAL_MODE], "headless")) || is(step->kind, "message")) hydra_text_format(out, "%s\n", step->id);
    }
}

static void normalized_step(const step_t *step, struct hydra_text *out) {
    hydra_text_format(out, "  - id: %s\n    kind: %s\n    needs: [%s]\n    retry: %ld\n    idempotent: %s\n", step->id, step->kind, step->needs, step->retry, step->idempotent);
    if (step->has[FIELD_RETRY_BACKOFF]) hydra_text_format(out, "    retry_backoff: %ld\n", step->backoff);
    if (step->has[FIELD_RETRY_ON]) hydra_text_format(out, "    retry_on: [%s]\n", step->retry_on);
    hydra_text_add(out, "    args:\n");
    for (size_t arg = 0; arg < ARG_COUNT; arg++) {
        bool brackets = arg == ARG_REQUIRES || arg == ARG_ARGV;
        if (*step->args[arg]) hydra_text_format(out, "      %s: %s%s%s\n", definition_args[arg], brackets ? "[" : "", step->args[arg], brackets ? "]" : "");
    }
}
static void print_normalized(const struct definition *definition, struct hydra_text *out) {
    hydra_text_format(out, "version: 1\nid: %s\n", definition->id);
    if (*definition->data) hydra_text_format(out, "data: %s\n", definition->data);
    if (*definition->description) hydra_text_format(out, "description: %s\n", definition->description);
    hydra_text_format(out, "parallelism: %ld\nresources:\n  disk_mb: %ld\n  max_heads: %ld\nsteps:\n", definition->parallelism, definition->disk_mb, definition->max_heads);
    for (size_t i = 0; i < definition->count; i++) normalized_step(placed(definition, i), out);
}

static void runtime_step(const step_t *step, struct hydra_text *out) {
    const char *source = step->args[ARG_SOURCE_STEP];
    hydra_text_format(out, "step\t%s\t%s\t%s\t%ld\t%s", step->id, step->kind, or_dash(step->needs), step->retry, step->idempotent);
    for (size_t arg = ARG_HEAD; arg <= ARG_ALLOW_SHELL; arg++) hydra_text_format(out, "\t%s", or_dash(step->args[arg]));
    hydra_text_format(out, "\t%s\n", or_dash(step->args[ARG_ARGV]));
    if (is(step->kind, "task")) hydra_text_format(out, "task_args\t%s\t%s%s%s\n", step->id, step->args[ARG_TASK_INPUT], *source ? "\t" : "", source);
    if (is(step->kind, "spawn") && *step->args[ARG_TERMINAL_MODE]) hydra_text_format(out, "terminal_mode\t%s\t%s\n", step->id, step->args[ARG_TERMINAL_MODE]);
    if (is(step->kind, "exec") && *step->args[ARG_PROFILE]) {
        hydra_text_format(out, "profile_args\t%s", step->id);
        for (size_t arg = ARG_PROMPT_FILE; arg <= ARG_RESUME_FROM; arg++) hydra_text_format(out, "\t%s", or_dash(step->args[arg]));
        hydra_text_add(out, "\n");
    }
    if (step->has[FIELD_RETRY_ON] || step->has[FIELD_RETRY_BACKOFF]) hydra_text_format(out, "retry_policy\t%s\t%s\t%ld\n", step->id, or_dash(step->retry_on), step->backoff);
}
static void print_runtime(const struct definition *definition, struct hydra_text *out) {
    hydra_text_format(out, "workflow\t%s\t%ld\t%ld\t%ld\n", definition->id, definition->parallelism, definition->disk_mb, definition->max_heads);
    for (size_t i = 0; i < definition->count; i++) runtime_step(placed(definition, i), out);
}

static void explain_args(const step_t *step, struct hydra_text *out) {
    const char *before = "; ";
    for (size_t arg = 0; arg < ARG_ARGV; arg++) if (*step->args[arg]) { hydra_text_format(out, "%s%s=%s", before, definition_args[arg], step->args[arg]); before = ", "; }
    if (*step->args[ARG_ARGV]) hydra_text_format(out, "%sargv=[%s]", before, step->args[ARG_ARGV]);
}
static void explain_fan_out(const struct definition *definition, const step_t *step, struct hydra_text *out) {
    struct hydra_text users = {0}; size_t count = 0; char *names;
    for (size_t i = 0; i < definition->count; i++)
        if (definition_names(definition->steps[i].needs, step->id)) hydra_text_format(&users, "%s%s", count++ ? "," : "", definition->steps[i].id);
    names = hydra_text_take(&users);
    if (count > 1) hydra_text_format(out, "Fan-out: %s -> %s\n", step->id, names ? names : "");
    free(names);
}
static void print_dry_run(const struct definition *definition, struct hydra_text *out) {
    size_t i;
    hydra_text_format(out, "Workflow %s (schema 1)\nLimits: parallelism=%ld, disk_mb=%ld, max_heads=%ld\n", definition->id, definition->parallelism, definition->disk_mb, definition->max_heads);
    for (i = 0; i < definition->count; i++) {
        const step_t *step = placed(definition, i);
        hydra_text_format(out, "%zu. %s [%s] after %s; retry=%ld; idempotent=%s", i + 1, step->id, step->kind, *step->needs ? step->needs : "root", step->retry, step->idempotent);
        explain_args(step, out);
        hydra_text_add(out, is(step->idempotent, "false") ? "; NON-IDEMPOTENT BOUNDARY\n" : "\n");
    }
    for (i = 0; i < definition->count; i++) if (strchr(definition->steps[i].needs, ',')) hydra_text_format(out, "Join: %s waits for %s\n", definition->steps[i].id, definition->steps[i].needs);
    for (i = 0; i < definition->count; i++) explain_fan_out(definition, &definition->steps[i], out);
    hydra_text_add(out, "No commands will be executed; Git, tmux, worktrees, and run state are unchanged.\n");
}

static const struct view { const char *mode; void (*print)(const struct definition *definition, struct hydra_text *out); } views[] = {
    {"normalized", print_normalized}, {"runtime", print_runtime}, {"data", print_data}, {"identity", print_identity}, {"terminal", print_terminal},
    {"validate", print_nothing}, {"dry-run", print_dry_run}};
static const struct view *view_of(const char *mode) {
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++) if (is(views[i].mode, mode)) return &views[i];
    return NULL;
}
bool definition_mode(const char *mode) { return view_of(mode) != NULL; }
char *definition_print(const struct definition *definition, const char *mode) {
    const struct view *view = view_of(mode); struct hydra_text out = {0};
    if (!view) return NULL;
    view->print(definition, &out);
    return hydra_text_take(&out);
}
char *definition_view(const char *file, const char *mode, bool quiet) {
    struct definition definition; char *text = NULL;
    if (definition_load(&definition, file)) text = definition_print(&definition, mode);
    else if (!quiet) fprintf(stderr, "%s\n", definition.error);
    definition_free(&definition);
    return text;
}
