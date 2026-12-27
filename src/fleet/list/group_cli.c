#include "fleet/list/list.h"
#include "fleet/support/answer.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra group status: the active heads of one group. */
#define RECOVERY "run hydra group status <name> --json"

static bool set(const char *value) { return strcmp(value, "-") != 0; }
static bool alive(const struct list_row *row) { return row->active || !set(row->session); }
static const char *mode_of(const struct list_row *row) { return row->headless ? "headless" : "interactive"; }
static size_t alive_count(const struct list_heads *list) {
    size_t count = 0;
    for (size_t i = 0; i < list->count; i++) count += alive(&list->rows[i]);
    return count;
}
static void print_json_row(const struct list_row *row) {
    bool pull = strspn(row->pull, "0123456789") == strlen(row->pull);
    fputs("{\"branch\": ", stdout); f_print_json(row->branch); fputs(", \"session\": ", stdout); f_print_json(row->session);
    printf(", \"terminal_mode\": \"%s\", \"status\": \"%s\", \"ai\": ", mode_of(row), alive(row) ? "active" : "dead");
    f_print_json_or_null(set(row->profile) ? row->profile : "");
    printf(", \"duration_seconds\": %lld, \"deps\": ", row->age);
    f_print_json_or_null(set(row->dependencies) ? row->dependencies : "");
    printf(", \"pr\": %s}", pull ? row->pull : "null");
}
static void print_json(const char *group, const struct list_heads *list) {
    size_t active = alive_count(list);
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"group status\",\"data\":{\"group\":", stdout); f_print_json(group);
    fputs(",\"sessions\":[", stdout);
    for (size_t i = 0; i < list->count; i++) { if (i) putchar(','); print_json_row(&list->rows[i]); }
    printf("],\"total\":%zu,\"active\":%zu,\"dead\":%zu}}\n", list->count, active, list->count - active);
}
static void print_row(const struct list_row *row) {
    printf("  %-6s %s -> %s [%s] ", alive(row) ? "[OK]" : "[DEAD]", row->branch, row->session, mode_of(row));
    if (row->age > 0) printf("(%s)", row->duration);
    if (set(row->profile)) printf(" [ai: %s]", row->profile);
    if (set(row->dependencies)) printf(" [deps: %s]", row->dependencies);
    if (set(row->pull)) printf(" [PR #%s]", row->pull);
    putchar('\n');
}
static void print_text(const char *group, const struct list_heads *list) {
    size_t active = alive_count(list);
    if (!list->count) { printf("No sessions found in group '%s'\n", group); return; }
    printf("Group Status: %s\n==========================\n\n", group);
    for (size_t i = 0; i < list->count; i++) print_row(&list->rows[i]);
    printf("\nSummary: %zu total, %zu active, %zu dead\n", list->count, active, list->count - active);
}
int group_status_command(int argc, char **argv) {
    struct list_heads list; const char *group = ""; bool json = f_json_requested(argc, argv); int status = 0;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "-j") || !strcmp(argv[i], "--json")) continue;
        if (argv[i][0] == '-' || *group) return f_refuse_argument(json, "group status", argv[i], RECOVERY);
        group = argv[i];
    }
    if (!*group) return f_refuse(json, "group status", "invalid_input", "Group name required", RECOVERY);
    if (!list_load(&list, group)) status = f_refuse(json, "group status", "state_unavailable", "the heads could not be read", "run hydra state verify");
    else if (json) print_json(group, &list);
    else print_text(group, &list);
    list_free(&list);
    return status;
}
