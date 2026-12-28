#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/land/land.h"
#include "fleet/steps/steps.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define COLUMNS 5
/* Splits a row in place; the columns that it has not are "". */
static void split(char *line, char *columns[COLUMNS]) {
    line[strcspn(line, "\n")] = '\0';
    for (size_t i = 0; i < COLUMNS; i++) {
        size_t length = strcspn(line, "\t"); bool last = !line[length];
        columns[i] = line; line += length;
        if (!last) *line++ = '\0';
    }
}

/* --- the run --- */

static bool created(const char *run, const char *branch) {
    char path[F_PATH], *line = NULL, *columns[COLUMNS]; size_t size = 0; FILE *roles; bool found = false;
    if (!f_record_file(run, "compiled.json") || f_path(path, sizeof(path), run, "plan-roles.tsv") || !(roles = fopen(path, "r"))) return false;
    while (!found && getline(&line, &size, roles) > 0) { split(line, columns); found = !strcmp(columns[2], "spawn") && !strcmp(columns[3], branch); }
    free(line);
    return !fclose(roles) && found;
}
void run_of_branch(const char *records, const char *branch, char run[F_PATH]) {
    char runs[F_PATH], path[F_PATH]; struct f_names names; int64_t latest = -1;
    *run = '\0';
    if (f_path(runs, sizeof(runs), records, "workflows/runs") || !f_names_load(&names, runs, "run_")) return;
    for (size_t i = 0; i < names.count; i++) {
        int64_t when;
        if (f_path(path, sizeof(path), runs, names.names[i]) || (when = f_record_number(path, "created-at")) < latest || !created(path, branch)) continue;
        latest = when;
        if (f_copy(run, F_PATH, path)) *run = '\0';
    }
    f_names_free(&names);
}

/* --- a head --- */

static bool has_untracked(const char *tree) {
    struct git git; bool any;
    if (!git_open(&git, tree, -1, (const char *const[]){"ls-files", "--others", "--exclude-standard", NULL})) return true;
    any = getc(git.out) != EOF;
    return git_close(&git) || any;
}
/* What removing says is for hydra kill; here one line tells it. */
static bool removed(const char *branch) {
    const struct removal how = {TREE_PROTECT, "none"}; pid_t pid; int status;
    (void)fflush(stdout);
    if (!(pid = fork())) {
        int null = open("/dev/null", O_WRONLY); bool done;
        if (null < 0 || dup2(null, STDOUT_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0) _exit(1);
        done = head_remove(branch, &how);
        (void)fflush(stdout);
        _exit(done ? 0 : 1);
    }
    if (pid < 0) return false;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return false;
    return WIFEXITED(status) && !WEXITSTATUS(status);
}
#define NAMED 20
/* Files that .gitignore names, which the agent of a plan left. */
static bool ignored_left(const struct subject *subject) {
    char records[F_PATH], project[64], run[F_PATH]; struct f_names left;
    if (!f_project_directory(records, project)) return false;
    run_of_branch(records, subject->branch, run);
    if (!*run) return false;
    left = step_ignored_left(run, subject->branch, subject->worktree);
    if (!left.count) return false;
    printf("The worker head %s is kept: its agent left files that .gitignore names, so they were not landed:\n", subject->branch);
    for (size_t i = 0; i < left.count && i < NAMED; i++) printf("  %s\n", left.names[i]);
    if (left.count > NAMED) printf("  and %zu more\n", left.count - NAMED);
    printf("They are in %s. Remove the head with hydra kill %s once you do not need them.\n", subject->worktree, subject->branch);
    f_names_free(&left);
    return true;
}
void head_retire(const struct subject *subject, bool keep) {
    const char *branch = subject->branch, *tree = subject->worktree; struct stat info; bool there = *tree && !stat(tree, &info) && S_ISDIR(info.st_mode);
    if (keep) { printf("The worker head %s is kept (--keep-head).\n", branch); return; }
    if (there && (!tracked_clean(tree) || has_untracked(tree))) {
        printf("The worker head %s is kept: its worktree has changes that are not on the branch. Remove it with hydra kill %s once they are kept elsewhere.\n", branch, branch);
        return;
    }
    if (there && ignored_left(subject)) return;
    if (removed(branch)) printf("The worker head %s was removed; branch %s is kept.\n", branch, branch);
    else printf("The worker head %s could not be removed; remove it with hydra kill %s.\n", branch, branch);
}

/* --- the heads that a run's merge steps merged --- */

struct run_step { char *id, *head, *merged; };
static bool rows_load(const char *run, struct run_step **rows, size_t *count) {
    char path[F_PATH], *line = NULL, *columns[COLUMNS]; size_t size = 0; FILE *hooks; bool good = true;
    *rows = NULL; *count = 0;
    if (f_path(path, sizeof(path), run, "plan-hooks.tsv") || !(hooks = fopen(path, "r"))) return true;
    while (good && getline(&line, &size, hooks) > 0) {
        struct run_step *more = realloc(*rows, (*count + 1) * sizeof(*more));
        if (!(good = more != NULL)) break;
        *rows = more;
        split(line, columns);
        more[*count] = (struct run_step){strdup(columns[0]), strdup(columns[2]), !strcmp(columns[1], "merge") ? strdup(columns[3]) : NULL};
        good = more[*count].id && more[*count].head; ++*count;
    }
    free(line);
    return !fclose(hooks) && good;
}
static void add_head(struct f_names *heads, const struct run_step *rows, size_t count, const char *id) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(rows[i].id, id)) continue;
        for (size_t j = 0; j < heads->count; j++) if (!strcmp(heads->names[j], rows[i].head)) return;
        (void)!names_add(heads, rows[i].head);
        return;
    }
}
void heads_retire(const struct subject *subject, const char *run, bool keep) {
    struct run_step *rows; size_t count; struct f_names heads = {0};
    if (rows_load(run, &rows, &count)) for (size_t i = 0; i < count; i++) {
        char *save = NULL;
        for (char *id = rows[i].merged ? strtok_r(rows[i].merged, ",", &save) : NULL; id; id = strtok_r(NULL, ",", &save)) add_head(&heads, rows, count, id);
    }
    for (size_t i = 0; i < heads.count; i++) {
        struct subject merged = {.by = {.command = "land", .quiet = true}};
        if (strcmp(heads.names[i], subject->branch) && subject_load(&merged, heads.names[i])) head_retire(&merged, keep);
    }
    for (size_t i = 0; i < count; i++) { free(rows[i].id); free(rows[i].head); free(rows[i].merged); }
    free(rows); f_names_free(&heads);
}
