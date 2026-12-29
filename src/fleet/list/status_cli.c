#include "fleet/list/list.h"
#include "fleet/support/answer.h"
#include "fleet/support/json.h"
#include "hydra_tmux.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct surroundings { char *tmux, *git, *path, *branch; };
static char *answer_or(char *answer, const char *otherwise) { return answer ? answer : strdup(otherwise); }
static bool look_around(struct surroundings *here) {
    struct tmux_call tmux = tmux_version(); char *git[] = {(char *)"git", (char *)"--version", NULL};
    char *root[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *branch[] = {(char *)"git", (char *)"branch", (char *)"--show-current", NULL};
    static const char prefix[] = "git version ";
    here->tmux = answer_or(f_answer_line(tmux_argv(&tmux)), "Not installed"); here->git = answer_or(f_answer_line(git), "Not installed");
    here->path = answer_or(f_answer_path(root), "");
    here->branch = here->path && *here->path ? answer_or(f_answer_line(branch), "Unknown") : strdup("");
    if (here->git && !strncmp(here->git, prefix, sizeof(prefix) - 1)) memmove(here->git, here->git + sizeof(prefix) - 1, strlen(here->git) - sizeof(prefix) + 2);
    return here->tmux && here->git && here->path && here->branch;
}
static void print_json(const struct surroundings *here, const struct list_heads *list, size_t active) {
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"status\",\"data\":{\"system\": {\"hydra_version\": \"%s\", \"tmux_version\": ", F_VERSION);
    f_print_json(here->tmux); fputs(", \"git_version\": ", stdout); f_print_json(here->git);
    fputs("}, \"repository\": {\"path\": ", stdout); f_print_json(here->path); fputs(", \"branch\": ", stdout); f_print_json(here->branch);
    fputs("}, \"sessions\": [", stdout);
    for (size_t i = 0; i < list->count; i++) {
        const struct list_row *row = &list->rows[i];
        if (i) putchar(',');
        list_print_identity(row);
        printf(", \"status\": \"%s\", \"duration_seconds\": %lld", row->active ? "active" : "dead", row->age);
        list_print_state(row); putchar('}');
    }
    printf("], \"summary\": {\"active\": %zu, \"dead\": %zu}}}\n", active, list->count - active);
}
static void print_heads(const struct list_heads *list, size_t active) {
    puts("Active Heads:");
    for (size_t i = 0; i < list->count; i++) {
        const struct list_row *row = &list->rows[i];
        printf("  [%s] %s -> %s ", row->active ? "OK" : "DEAD", row->branch, row->session);
        list_print_age_and_agent(row); putchar(' '); list_print_lifecycle(row); putchar('\n');
    }
    printf("\nSummary:\n  Active Sessions: %zu\n  Dead Sessions: %zu\n", active, list->count - active);
    if (active < list->count) puts("\nNote: Dead sessions can be regenerated with 'hydra regenerate'");
}
static void print_text(const struct surroundings *here, const struct list_heads *list, size_t active) {
    printf("Hydra Status Report\n==================\n\nSystem Information:\n  Hydra Version: %s\n  tmux Version: %s\n  Git Version: %s\n\n", F_VERSION, here->tmux, here->git);
    if (*here->path) printf("Repository:\n  Path: %s\n  Current Branch: %s\n\n", here->path, here->branch);
    if (list->count) print_heads(list, active); else puts("No active Hydra heads");
}
static bool print_status(const struct surroundings *here, struct list_heads *list, bool json) {
    size_t active = 0;
    if (!list_load(list, NULL)) return false;
    for (size_t i = 0; i < list->count; i++) active += list->rows[i].active;
    if (json) print_json(here, list, active); else print_text(here, list, active);
    return true;
}
int status_command(int argc, char **argv) {
    struct surroundings here; struct list_heads list = {0}; const char *wrong = NULL; bool json = false, printed;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "-j") || !strcmp(argv[i], "--json")) json = true;
        else if (!wrong) wrong = argv[i];
    }
    if (wrong) return f_refuse_argument(json, "status", wrong, "run hydra status --json");
    printed = look_around(&here) && print_status(&here, &list, json);
    list_free(&list); free(here.tmux); free(here.git); free(here.path); free(here.branch);
    return printed ? 0 : f_refuse(json, "status", "state_unavailable", "the heads could not be read", "run hydra state verify");
}
