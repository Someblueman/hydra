#include "fleet/list/list.h"
#include "fleet/support/answer.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t active_count(const struct list_heads *list) {
    size_t active = 0;
    for (size_t i = 0; i < list->count; i++) active += list->rows[i].active;
    return active;
}
static bool set(const char *value) { return strcmp(value, "-") != 0; }
static const char *digits_or_null(const char *value) { return *value && strspn(value, "0123456789") == strlen(value) ? value : "null"; }

static void print_json_row(const struct list_row *row) {
    list_print_identity(row);
    fputs(", \"group\": ", stdout); f_print_json_or_null(set(row->group) ? row->group : "");
    printf(", \"status\": \"%s\", \"duration_seconds\": %lld, \"duration_human\": \"%s\", \"timestamp\": %s, \"current\": %s, \"deps\": ",
        row->active ? "active" : "dead", row->age, *row->duration ? row->duration : "0s", digits_or_null(row->created), row->current ? "true" : "false");
    f_print_json_or_null(set(row->dependencies) ? row->dependencies : "");
    printf(", \"pr\": %s, \"pr_status\": ", digits_or_null(row->pull)); f_print_json_or_null(row->pull_state ? row->pull_state : "");
    list_print_state(row);
    fputs(", \"git\": ", stdout);
    if (row->base_ref) {
        fputs("{\"base_ref\":", stdout); f_print_json(row->base_ref);
        printf(",\"ahead\":%lld,\"behind\":%lld,\"dirty_paths\":%lld}", row->ahead, row->behind, row->dirty);
    } else fputs("null", stdout);
    putchar('}');
}
static void print_json(const struct list_heads *list) {
    size_t active = active_count(list);
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"list\",\"data\":{\"sessions\":[", stdout);
    for (size_t i = 0; i < list->count; i++) { if (i) putchar(','); print_json_row(&list->rows[i]); }
    printf("],\"total\":%zu,\"active\":%zu,\"dead\":%zu}}\n", list->count, active, list->count - active);
}
static void print_pull(const struct list_row *row) {
    bool known = row->pull_state && strcmp(row->pull_state, "UNKNOWN");
    printf(" [PR #%s%s%s]", row->pull, known ? " " : "", known ? row->pull_state : "");
}
static void print_git(const struct list_row *row) {
    if (row->base_ref) printf(" [git: +%lld/-%lld dirty=%lld]", row->ahead, row->behind, row->dirty);
    else if (*row->state.instance) fputs(" [git: unavailable]", stdout);
}
static const char *row_end(const struct list_row *row) {
    if (!row->active) return " (dead)";
    return row->current ? " (current)" : "";
}
static void print_long_row(const struct list_row *row, bool git) {
    printf("%c %s -> %s ", row->current && row->active ? '*' : ' ', row->branch, row->session);
    list_print_age_and_agent(row);
    if (set(row->group)) printf(" [group: %s]", row->group);
    if (set(row->dependencies)) printf(" --after %s", row->dependencies);
    if (set(row->pull)) print_pull(row);
    putchar(' '); list_print_lifecycle(row);
    if (git) print_git(row);
    puts(row_end(row));
}

static int by_group(const void *left, const void *right) {
    return strcmp((*(const struct list_row *const *)left)->group, (*(const struct list_row *const *)right)->group);
}
/* The rows that have a group, the ones of a group together. */
static size_t rows_by_group(const struct list_heads *list, const struct list_row **rows) {
    size_t count = 0;
    for (size_t i = 0; i < list->count; i++) if (set(list->rows[i].group)) rows[count++] = &list->rows[i];
    qsort(rows, count, sizeof(*rows), by_group);
    return count;
}
static void print_group(const char *name, size_t heads, bool json, bool first) {
    if (!json) { printf("  %s (%zu sessions)\n", name, heads); return; }
    fputs(first ? "{\"name\": " : ",{\"name\": ", stdout); f_print_json(name); printf(", \"count\": %zu}", heads);
}
static int print_groups(const struct list_heads *list, bool json) {
    const struct list_row **rows = calloc(list->count + 1U, sizeof(*rows)); size_t count, first = 0;
    if (!rows) return 1;
    count = rows_by_group(list, rows);
    if (json) fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"list\",\"data\":{\"groups\":[", stdout);
    else puts(count ? "Groups:" : "No groups defined");
    for (size_t next = 1; next <= count; next++) {
        if (next < count && !by_group(&rows[first], &rows[next])) continue;
        print_group(rows[first]->group, next - first, json, !first);
        first = next;
    }
    if (json) puts("]}}");
    free(rows);
    return 0;
}

/* BRANCH or BRANCH:CONDITION; a branch alone stands for its completion policy. */
static void print_dependency(const struct list_heads *list, char *dependency) {
    char *colon = strchr(dependency, ':'); struct f_lifecycle state; bool met;
    if (colon) *colon = '\0';
    met = f_lifecycle_load(&state, f_heads_find(&list->heads, dependency), &list->sessions) && f_lifecycle_meets(&state, colon ? colon + 1 : "complete");
    f_lifecycle_free(&state);
    if (colon) *colon = ':';
    printf("    [%s] %s\n", met ? "done" : "wait", dependency);
}
static int print_dependencies(struct list_heads *list) {
    puts("Session Dependencies:\n");
    for (size_t i = 0; i < list->count; i++) {
        struct list_row *row = &list->rows[i]; char *rest = NULL;
        if (!set(row->dependencies)) continue;
        printf("%s\n  depends on:\n", row->branch);
        for (char *one = strtok_r(row->dependencies, ",", &rest); one; one = strtok_r(NULL, ",", &rest)) print_dependency(list, one);
        putchar('\n');
    }
    return 0;
}

struct options { bool json, verbose, groups, dependencies, no_pulls, refresh, git; const char *group; };
static bool json_requested(int argc, char **argv) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], "-j") || !strcmp(argv[i], "--json")) return true;
    return false;
}
static bool *flag(struct options *options, const char *word) {
    const struct { const char *word; bool *value; } flags[] = {{"--json", &options->json}, {"-j", &options->json}, {"--verbose", &options->verbose},
        {"--groups", &options->groups}, {"--deps", &options->dependencies}, {"--no-pr-status", &options->no_pulls}, {"--refresh-pr-status", &options->refresh}, {"--git", &options->git}};
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) if (!strcmp(word, flags[i].word)) return flags[i].value;
    return NULL;
}
static int options_read(struct options *options, int argc, char **argv) {
    bool json = json_requested(argc, argv);
    for (int i = 0; i < argc; i++) {
        bool *value = flag(options, argv[i]);
        if (value) *value = true;
        else if (strcmp(argv[i], "-g") && strcmp(argv[i], "--group")) return f_refuse_argument(json, "list", argv[i], "run hydra help");
        else if (++i < argc) options->group = argv[i];
        else return f_refuse(json, "list", "invalid_input", "--group requires a name", "run hydra list --help");
    }
    if (options->dependencies && json)
        return f_refuse(true, "list", "unsupported_combination", "--deps does not have a JSON representation", "use hydra list --json without --deps");
    return 0;
}
static int print_heads(struct list_heads *list, const struct options *options) {
    list_facts(list, (struct list_wants){options->git, !options->no_pulls && (options->json || options->verbose || options->refresh), options->refresh});
    if (options->json) { print_json(list); return 0; }
    if (options->group) printf("Active Hydra heads in group '%s':\n\n", options->group); else puts("Active Hydra heads:\n");
    if (!options->verbose) list_print_table(list, options->git);
    else for (size_t i = 0; i < list->count; i++) print_long_row(&list->rows[i], options->git);
    return 0;
}
int list_command(int argc, char **argv) {
    struct options options = {0}; struct list_heads list; int status = options_read(&options, argc, argv);
    if (status) return status;
    /* Groups and dependencies are those of every head. */
    if (options.groups || options.dependencies) options.group = NULL;
    if (!list_load(&list, options.group)) status = f_refuse(options.json, "list", "state_unavailable", "the heads could not be read", "run hydra state verify");
    else if (options.dependencies) status = print_dependencies(&list);
    else if (options.groups) status = print_groups(&list, options.json);
    else if (!list.any && !options.json) puts("No active Hydra heads");
    else status = print_heads(&list, &options);
    list_free(&list);
    return status;
}
