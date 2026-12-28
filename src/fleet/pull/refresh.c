#include "fleet/pull/pull.h"
#include "fleet/list/list.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/parallel.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How many heads are asked about at once. */
#define AT_ONCE 6U

static unsigned patience(void) {
    const char *text = getenv("HYDRA_PR_TIMEOUT_SECONDS"); long seconds = text && strlen(text) < 6 ? strtol(text, NULL, 10) : 0;
    return seconds > 0 ? (unsigned)seconds : 20;
}
static void first_line(char *text, char line[256]) {
    pull_plain(text);
    text += strspn(text, " \t\n"); text[strcspn(text, "\n")] = '\0';
    if (strlen(text) > 200) text[200] = '\0';
    (void)hydra_text_show(line, 256, text);
}
bool pull_gh(char *const argv[], char **out, char complaint[256]) {
    struct f_capture cap = {0}; int failed = f_run(argv, NULL, 0, patience(), &cap); bool done = !failed && !cap.status;
    *out = NULL; *complaint = '\0';
    if (done) { *out = cap.out; cap.out = NULL; }
    else if (cap.timeout) (void)hydra_text_show(complaint, 256, "GitHub did not answer in time");
    else if (cap.err) first_line(cap.err, complaint);
    if (!done && !*complaint && f_format(complaint, 256, "gh failed with status %d", cap.status)) *complaint = 0;
    f_capture_free(&cap);
    return done && *out;
}

/* Whether GitHub can know this branch: it has a pull request on record, or
 * some remote's copy of the branch exists here. */
static bool pushed(const char *branch) {
    char pattern[F_PATH], *argv[] = {(char *)"git", (char *)"for-each-ref", (char *)"--count=1", (char *)"--format=x", pattern, NULL}, *found; bool there;
    if (f_format(pattern, sizeof(pattern), "refs/remotes/*/%s", branch)) return false;
    found = f_answer_line(argv); there = found && *found;
    free(found);
    return there;
}
static bool ask(const char *branch, const char *number, char **rows, char complaint[256]) {
    char *query = pull_query(), *program = pull_program(), field[F_PATH], known[64]; struct hydra_text text = {0}; char *asked; bool done;
    char *argv[] = {(char *)"gh", (char *)"api", (char *)"graphql", (char *)"-F", (char *)"owner={owner}", (char *)"-F", (char *)"name={repo}", (char *)"-f", field, (char *)"-F", known,
        (char *)"-F", (char *)(*number ? "known=true" : "known=false"), (char *)"-f", NULL, (char *)"--jq", program, NULL};
    *rows = NULL; *complaint = '\0';
    if (query) hydra_text_format(&text, "query=%s", query);
    asked = hydra_text_take(&text); argv[14] = asked;
    done = query && program && asked && !f_format(field, sizeof(field), "branch=%s", branch) && !f_format(known, sizeof(known), "number=%s", *number ? number : "0") && pull_gh(argv, rows, complaint);
    free(query); free(program); free(asked);
    return done;
}
static bool forget_error(const struct f_head *head) {
    char path[F_PATH];
    if (!f_format(path, sizeof(path), "%s/pull-request/error", head->directory)) (void)remove(path);
    return true;
}
static bool keep_error(const struct f_head *head, const char *reason) {
    char directory[F_PATH];
    return f_record_make(head->directory, "pull-request") && !f_path(directory, sizeof(directory), head->directory, "pull-request") && f_record_put(directory, "error", reason);
}
static bool record(const struct f_caller *caller, const char *branch, const struct f_head *head, char *rows, const char *number) {
    struct pull_record answer; bool done;
    if (!pull_parse(&answer, rows)) { pull_free(&answer); return f_say_no(caller, "answer_unknown", "see it with gh pr status", "GitHub's answer was not understood"); }
    done = pull_save(&answer, head) && forget_error(head) && (!strcmp(answer.number, number) || f_head_put(branch, "pr", answer.number));
    if (!done) (void)f_say_failed(caller);
    pull_free(&answer);
    return done;
}
bool pull_refresh(const struct f_caller *caller, const char *branch) {
    struct f_head head; char number[32], *rows, complaint[256];
    if (!f_head_of_branch(branch, &head)) return f_say_no(caller, "head_not_found", "run hydra list", "No head found for branch '%s'", branch);
    f_record_copy(head.directory, "pr", number, sizeof(number));
    if (strspn(number, "0123456789") != strlen(number)) *number = '\0';
    if (!*number && !pushed(branch)) return true;
    if (!ask(branch, number, &rows, complaint)) {
        if (!keep_error(&head, complaint)) fputs("Warning: the failure could not be recorded\n", stderr);
        return f_say_no(caller, "github_failed", "run gh auth status, then try again", "Could not read the pull request of '%s': %s", branch, complaint);
    }
    if (*rows) return record(caller, branch, &head, rows, number);
    free(rows);
    return forget_error(&head);
}
struct several { const struct f_caller *caller; const struct list_heads *list; };
static json_object *refresh_one(void *context, size_t item) {
    const struct several *all = context;
    return pull_refresh(all->caller, all->list->rows[item].branch) ? json_object_new_boolean(true) : NULL;
}
bool pull_refresh_all(const struct f_caller *caller) {
    struct f_caller each = *caller; struct list_heads list; struct several all = {&each, &list}; json_object *results; bool done = false;
    each.json = false;
    if (!list_load(&list, NULL)) { list_free(&list); return f_say_failed(caller); }
    if ((results = f_parallel(list.count, AT_ONCE, 64, refresh_one, &all))) {
        done = true;
        for (size_t i = 0; i < list.count; i++) if (!json_object_array_get_idx(results, i)) done = false;
    }
    json_object_put(results); list_free(&list);
    return done;
}
