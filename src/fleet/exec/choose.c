#define _XOPEN_SOURCE 700
#include "fleet/exec/exec.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool is_directory(const char *path) { struct stat info; return !stat(path, &info) && S_ISDIR(info.st_mode); }
static bool take(struct exec_head *found, const struct f_head *head, const char *branch) {
    char instances[F_PATH];
    *found = (struct exec_head){.head = *head, .branch = strdup(branch)};
    if (!found->branch) return false;
    f_record_copy(head->directory, "current-instance", found->instance, sizeof(found->instance));
    if (!f_valid_id(found->instance, "instance_") || f_path(instances, sizeof(instances), head->directory, "instances") || !f_record_directory(instances, found->instance)) {
        fprintf(stderr, "Error: head '%s' has no valid current instance\n", branch);
        return false;
    }
    f_record_copy(head->directory, "worktree", found->worktree, sizeof(found->worktree));
    return true;
}
bool exec_head_load(struct exec_head *found, const struct f_heads *heads, const char *branch) {
    const struct f_head *head = f_heads_find(heads, branch);
    *found = (struct exec_head){0};
    if (head) return take(found, head, branch);
    fprintf(stderr, "Error: no Hydra head for branch '%s'\n", branch);
    return false;
}

static bool usable(const struct exec_run *run, const struct exec_head *added) {
    if (!is_directory(added->worktree)) { fprintf(stderr, "Error: worktree for '%s' is unavailable\n", added->branch); return false; }
    for (size_t i = 0; i < run->count; i++)
        if (!strcmp(run->heads[i].head.id, added->head.id)) { fprintf(stderr, "Error: head '%s' was selected more than once\n", added->branch); return false; }
    return true;
}
/* Counts it first, so that it is freed with the others. */
static bool chosen(struct exec_run *run, bool loaded) { return loaded && usable(run, &run->heads[run->count]) && ++run->count; }
static bool of_names(struct exec_run *run, const struct f_heads *heads, const struct exec_choice *choice) {
    for (size_t i = 0; i < choice->count; i++) if (!chosen(run, exec_head_load(&run->heads[run->count], heads, choice->branches[i]))) return false;
    return true;
}
/* The ones that work: a head that was stopped is history. */
static bool wanted(const struct f_head *head, const char *group, bool *broken) {
    static const char *const working[] = {"running", "headless", "stopping"};
    if (group && !f_record_is(head->directory, "group", group)) return false;
    if (f_record_is(head->directory, "desired-state", "stopped")) return false;
    for (size_t i = 0; i < sizeof(working) / sizeof(*working); i++) if (f_record_is(head->directory, "desired-state", working[i])) return true;
    fprintf(stderr, "Error: invalid desired state in %s\n", head->directory);
    *broken = true;
    return false;
}
static bool of_project(struct exec_run *run, const struct f_heads *heads, const char *group) {
    bool broken = false;
    for (size_t i = 0; !broken && i < heads->count; i++) {
        const struct f_head_row *row = &heads->rows[i];
        if (wanted(&row->head, group, &broken) && !chosen(run, take(&run->heads[run->count], &row->head, row->branch))) return false;
    }
    if (!broken && !run->count) fputs("Error: selection contains no available worktrees\n", stderr);
    return !broken && run->count;
}
static bool of_checkout(struct exec_run *run, const struct f_heads *heads) {
    char *argv[] = {(char *)"git", (char *)"branch", (char *)"--show-current", NULL}, *branch = f_answer_line(argv); bool found = branch && *branch;
    if (!found) fputs("Error: select a branch, group, or --all\n", stderr);
    found = found && chosen(run, exec_head_load(&run->heads[run->count], heads, branch));
    free(branch);
    return found;
}
bool exec_choose(struct exec_run *run, const struct exec_choice *choice) {
    struct f_heads heads; bool done = false;
    if (f_heads_load(&heads) && (run->heads = calloc(heads.count + choice->count + 1, sizeof(*run->heads))))
        done = choice->count ? of_names(run, &heads, choice) : choice->group || choice->all ? of_project(run, &heads, choice->group) : of_checkout(run, &heads);
    f_heads_free(&heads);
    return done;
}
