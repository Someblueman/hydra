#include "fleet/worktree/worktree.h"
#include "fleet/worktree/disk_usage.h"
#include "fleet/worktree/leftover.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool is_directory(const char *path) { struct stat info; return *path && !stat(path, &info) && S_ISDIR(info.st_mode); }

static bool print_head(const char *directory, const char *id, bool json, bool first) {
    char head[F_PATH], *branch, *path; unsigned long long tree = 0, state = 0; bool read;
    if (f_path(head, sizeof(head), directory, id)) return false;
    branch = f_record_text(head, "branch"); path = f_record_text(head, "worktree"); read = branch && path;
    /* A part that cannot be read is left out of the size. */
    if (read && is_directory(path)) (void)disk_usage(path, 0, &tree);
    (void)disk_usage(head, 0, &state);
    if (read && json) {
        fputs(first ? "{\"head_id\":" : ",{\"head_id\":", stdout); f_print_json(id); fputs(",\"branch\":", stdout); f_print_json(branch);
        printf(",\"worktree_kib\":%llu,\"state_kib\":%llu,\"path\":", tree, state); f_print_json(path); putchar('}');
    } else if (read) printf("%s\t%s\t%llu\t%llu\t%s\thead\n", id, branch, tree, state, path);
    free(branch); free(path);
    return read;
}
static bool print_heads(const char *directory, const struct f_names *heads, bool json) {
    bool good = true, first = true;
    for (size_t i = 0; good && !f_stopped && i < heads->count; i++)
        if (f_record_directory(directory, heads->names[i])) { good = print_head(directory, heads->names[i], json, first); first = false; }
    return good;
}

static void print_leftover_json(const struct leftover *row, bool first) {
    fputs(first ? "{\"branch\":" : ",{\"branch\":", stdout);
    if (!strcmp(row->branch, "-")) fputs("null", stdout); else f_print_json(row->branch);
    if (row->sized) printf(",\"worktree_kib\":%llu", row->kib); else fputs(",\"worktree_kib\":null", stdout);
    printf(",\"uncommitted_changes\":%s,\"path\":", row->dirty ? "true" : "false");
    f_print_json(row->path); putchar('}');
}
static void print_leftover(const struct leftover *row) {
    char size[32] = "unknown";
    if (row->sized && f_format(size, sizeof(size), "%llu", row->kib)) *size = '\0';
    printf("-\t%s\t%s\t-\t%s\t%s\n", row->branch, size, row->path, row->dirty ? "leftover-dirty" : "leftover");
}
static bool print_leftovers(bool json) {
    struct leftovers left; const bool good = leftovers_load(&left);
    leftovers_measure(&left);
    for (size_t i = 0; i < left.count; i++) if (json) print_leftover_json(&left.rows[i], !i); else print_leftover(&left.rows[i]);
    leftovers_free(&left);
    return good;
}

static int refuse_arguments(int argc, char **argv) {
    struct hydra_text text = {0}; char *message;
    hydra_text_add(&text, "unexpected arguments:");
    for (int i = 0; i < argc; i++) hydra_text_format(&text, " %s", argv[i]);
    message = hydra_text_take(&text);
    (void)f_refuse(f_json_requested(argc, argv), "du", "invalid_input", message ? message : "unexpected arguments", "run hydra du --help");
    free(message);
    return 1;
}
int du_command(int argc, char **argv) {
    char project[64], directory[F_PATH], heads[F_PATH]; struct f_names names; bool json = argc == 1 && !strcmp(argv[0], "--json"), good;
    if (argc > (int)json) return refuse_arguments(argc, argv);
    if (!f_project_directory(directory, project) || f_path(heads, sizeof(heads), directory, "heads") || !f_names_load(&names, heads, "head_")) return 1;
    fputs(json ? "{\"schema_version\":1,\"ok\":true,\"command\":\"du\",\"data\":{\"heads\":[" : "HEAD\tBRANCH\tWORKTREE_KIB\tSTATE_KIB\tPATH\tKIND\n", stdout);
    good = print_heads(heads, &names, json);
    if (json) fputs("],\"leftover\":[", stdout);
    good = print_leftovers(json) && good;
    if (json) puts("]}}");
    f_names_free(&names);
    return f_stopped ? 128 + (int)f_stopped : good ? 0 : 1;
}
