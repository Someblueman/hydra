#include "fleet/worktree/worktree.h"
#include "fleet/worktree/disk_usage.h"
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

/* How long the walk of one leftover worktree may take, as for doctor. */
static unsigned size_seconds(void) {
    const char *text = getenv("HYDRA_WORKTREE_SIZE_TIMEOUT"); unsigned long seconds;
    if (!text || !*text || strspn(text, "0123456789") != strlen(text)) return 5;
    seconds = strtoul(text, NULL, 10);
    return !seconds ? 2 : seconds > 86400 ? 86400 : (unsigned)seconds;
}
static void print_leftover_json(const char *branch, const char *size, bool dirty, const char *path, bool first) {
    fputs(first ? "{\"branch\":" : ",{\"branch\":", stdout);
    if (!strcmp(branch, "-")) fputs("null", stdout); else f_print_json(branch);
    printf(",\"worktree_kib\":%s,\"uncommitted_changes\":%s,\"path\":", *size ? size : "null", dirty ? "true" : "false");
    f_print_json(path); putchar('}');
}
static void print_leftover(const char *state, const char *branch, const char *path, bool json, bool first) {
    unsigned long long kib = 0; char size[32] = ""; bool dirty = strcmp(state, "clean") != 0;
    if (disk_usage(path, size_seconds(), &kib) && f_format(size, sizeof(size), "%llu", kib)) *size = '\0';
    if (json) print_leftover_json(branch, size, dirty, path, first);
    else printf("-\t%s\t%s\t-\t%s\t%s\n", branch, *size ? size : "unknown", path, dirty ? "leftover-dirty" : "leftover");
}
/* The rows of worktree_orphan_rows: state, branch and path between tabs. */
static void print_leftovers(bool json) {
    char *line = NULL, *branch, *path; size_t size = 0; ssize_t length; bool first = true;
    while ((length = getline(&line, &size, stdin)) > 0) {
        if (line[length - 1] == '\n') line[length - 1] = '\0';
        if (!(branch = strchr(line, '\t')) || !(path = strchr(branch + 1, '\t')) || !path[1]) continue;
        *branch++ = '\0'; *path++ = '\0';
        print_leftover(line, branch, path, json, first); first = false;
    }
    free(line);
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
    print_leftovers(json);
    if (json) puts("]}}");
    f_names_free(&names);
    return f_stopped ? 128 + (int)f_stopped : good ? 0 : 1;
}
