#define _XOPEN_SOURCE 700
#include "fleet/integrate/integrate.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* --- a list --- */

static void candidate_free(struct candidate *row) { free(row->head); free(row->branch); free(row->commit); free(row->base); }
void candidates_free(struct candidates *candidates) {
    for (size_t i = 0; i < candidates->count; i++) candidate_free(&candidates->rows[i]);
    free(candidates->rows);
    *candidates = (struct candidates){0};
}
static bool add(struct candidates *list, const char *head, const char *branch, const char *commit, const char *base) {
    struct candidate *more = realloc(list->rows, (list->count + 1) * sizeof(*more)), *row;
    if (!more) return false;
    list->rows = more; row = &more[list->count++];
    *row = (struct candidate){strdup(head), strdup(branch), strdup(commit), strdup(base)};
    return row->head && row->branch && row->commit && row->base;
}
static bool add_line(struct candidates *list, char *line) {
    char *columns[4];
    for (size_t i = 0; i < 4; i++) {
        size_t length = strcspn(line, "\t");
        columns[i] = line; line += length;
        if (i < 3 && !*line) return false;
        if (i < 3) *line++ = '\0';
    }
    return *columns[0] && *columns[1] && *columns[2] && add(list, columns[0], columns[1], columns[2], columns[3]);
}
static bool add_lines(struct candidates *list, char *text) {
    bool good = true; char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); good && line; line = strtok_r(NULL, "\n", &save)) good = add_line(list, line);
    return good;
}
bool candidates_load(struct candidates *found, const char *report) {
    char path[F_PATH], *text = f_path(path, sizeof(path), report, "candidates.tsv") ? NULL : f_read(path, F_LIMIT); bool good;
    *found = (struct candidates){0};
    good = text && add_lines(found, text) && found->count;
    free(text);
    return good;
}
char *candidates_text(const struct candidates *candidates) {
    struct hydra_text text = {0};
    for (size_t i = 0; i < candidates->count; i++) { const struct candidate *row = &candidates->rows[i]; hydra_text_format(&text, "%s\t%s\t%s\t%s\n", row->head, row->branch, row->commit, row->base); }
    return hydra_text_take(&text);
}

/* --- which heads --- */

static bool ready(struct candidates *found, const struct f_caller *by, const char *branch) {
    struct subject subject = {.by = *by}; char instance[64], path[F_PATH], outcome[64], commit[COMMIT], label[512];
    if (!subject_load(&subject, branch) || f_format(label, sizeof(label), "candidate '%s'", branch) || !tree_clean(by, subject.worktree, label)) return false;
    f_record_copy(subject.head.directory, "current-instance", instance, sizeof(instance));
    if (f_format(path, sizeof(path), "%s/instances/%s", subject.head.directory, instance)) return f_say_failed(by);
    f_record_copy(path, "declared-outcome", outcome, sizeof(outcome));
    if (strcmp(outcome, "done") && strcmp(outcome, "complete")) return f_say_no(by, "not_completed", "wait for it, or record how it ended with hydra outcome", "candidate '%s' is not completed", branch);
    if (!commit_of(subject.worktree, "HEAD", commit)) return f_say_no(by, "git_failed", "run git status in its worktree", "the commit of candidate '%s' cannot be read", branch);
    return add(found, subject.head.id, branch, commit, subject.base) || f_say_failed(by);
}
/* The heads that the spawn steps of a run made. */
static bool of_run(struct f_names *branches, const char *run) {
    char path[F_PATH], *line = NULL; size_t size = 0; FILE *graph = f_path(path, sizeof(path), run, "graph.tsv") ? NULL : fopen(path, "r"); bool good = graph != NULL;
    while (good && getline(&line, &size, graph) > 0) {
        char *columns[8], *at = line; size_t count = 0;
        line[strcspn(line, "\n")] = '\0';
        for (; count < 8 && at; count++) { columns[count] = at; if ((at = strchr(at, '\t'))) *at++ = '\0'; }
        if (count == 8 && !strcmp(columns[0], "step") && !strcmp(columns[2], "spawn") && *columns[7] && strcmp(columns[7], "-")) good = names_add(branches, columns[7]);
    }
    free(line);
    if (graph) (void)fclose(graph);
    return good;
}
/* The heads of a group, the oldest first. */
struct member { int64_t made; const char *branch; };
static int by_age(const void *left, const void *right) {
    const struct member *a = left, *b = right;
    return a->made != b->made ? (a->made < b->made ? -1 : 1) : strcmp(a->branch, b->branch);
}
static bool of_group(struct f_names *branches, const char *group) {
    struct f_heads heads; struct member *members = NULL; size_t count = 0; bool good = f_heads_load(&heads) && (members = calloc(heads.count + 1, sizeof(*members)));
    for (size_t i = 0; good && i < heads.count; i++) {
        const struct f_head_row *row = &heads.rows[i];
        if (row->branch && *row->branch && f_record_is(row->head.directory, "group", group)) members[count++] = (struct member){f_record_number(row->head.directory, "created-at"), row->branch};
    }
    if (count) qsort(members, count, sizeof(*members), by_age);
    for (size_t i = 0; good && i < count; i++) good = names_add(branches, members[i].branch);
    free(members); f_heads_free(&heads);
    return good;
}
static bool of_collection(struct candidates *found, const struct f_caller *by, const char *collection) {
    char here[] = ".", *argv[] = {(char *)f_hydra, (char *)"fleet", (char *)"task", (char *)"collected", (char *)"--into", here, (char *)"--id", (char *)collection, (char *)"--format", (char *)"candidates", NULL}; struct f_capture cap = {0}; bool good;
    good = !f_run(argv, NULL, 0, 60, &cap) && !cap.status && cap.out;
    if (!good) {
        json_object *answer = cap.out ? f_parse(cap.out) : NULL; const char *why = f_string(f_field(answer, "error"), "message");
        (void)f_say_no(by, "not_ready", "collect the task with hydra fleet task collect", "%s", why && *why ? why : "the collected task cannot be read");
        json_object_put(answer);
    } else good = add_lines(found, cap.out) || f_say_failed(by);
    f_capture_free(&cap);
    return good;
}
bool candidates_select(struct candidates *found, const struct f_caller *by, const char *selector) {
    char run[F_PATH]; struct f_names branches = {0}; struct stat info; bool good;
    *found = (struct candidates){0};
    if (!strncmp(selector, "task:collection_", 16)) return of_collection(found, by, selector + 5);
    if (f_valid_id(selector, "run_") && !f_format(run, sizeof(run), "%s/workflows/runs/%s", by->records, selector) && !stat(run, &info)) {
        if (!f_record_is(run, "state", "succeeded")) return f_say_no(by, "not_ready", "see hydra workflow status", "workflow run '%s' is not completed successfully", selector);
        good = of_run(&branches, run) || f_say_failed(by);
    } else good = of_group(&branches, selector) || f_say_failed(by);
    for (size_t i = 0; good && i < branches.count; i++)
        if (!ready(found, by, branches.names[i])) good = f_say_no(by, "not_ready", "a run or group is integrated whole", "run or group '%s' has a candidate that is not ready; nothing was selected", selector);
    if (good && !found->count) good = f_say_no(by, "not_ready", "name a workflow run, a group of heads or task:<collection>", "run or group '%s' has no completed candidates", selector);
    f_names_free(&branches);
    return good;
}

/* --- later --- */

static bool remote_current(const struct candidate *candidate) {
    const char *ref = candidate->branch, *last = strrchr(ref, '/'); char now[COMMIT];
    return !strncmp(ref, "refs/hydra/tasks/collection_", 28) && last && !strcmp(last + 1, candidate->head + strlen("remote_")) && git_run(NULL, -1, (const char *const[]){"symbolic-ref", "--quiet", ref, NULL}) &&
        commit_of(NULL, ref, now) && !strcmp(now, candidate->commit);
}
bool candidate_current(const struct f_caller *by, const struct candidate *candidate) {
    char head[F_PATH], tree[F_PATH], now[COMMIT];
    if (!strncmp(candidate->head, "remote_head_", 12)) return remote_current(candidate);
    if (f_format(head, sizeof(head), "%s/heads/%s", by->records, candidate->head)) return false;
    f_record_copy(head, "worktree", tree, sizeof(tree));
    return *tree && commit_of(tree, "HEAD", now) && !strcmp(now, candidate->commit);
}
