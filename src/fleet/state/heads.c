#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

#define FIELD_LIMIT 65536U

static bool valid_id(const char *id, const char *kind) {
    size_t length = strlen(kind), rest = strlen(id);
    if (rest <= length || rest >= 64 || strncmp(id, kind, length)) return false;
    return strspn(id + length, "0123456789abcdef") == rest - length;
}
/* The first line of what a command prints, to free; NULL when it failed. */
static char *asked(char *const argv[]) {
    struct f_capture cap = {0}; char *answer = NULL;
    if (!f_run(argv, NULL, 0, 5, &cap) && !cap.status && cap.out) {
        cap.out[strcspn(cap.out, "\r\n")] = '\0';
        answer = cap.out; cap.out = NULL;
    }
    f_capture_free(&cap);
    return answer;
}
bool f_project_id(char id[64]) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL};
    char *common = asked(argv), *recorded = common ? f_read_line(common, "hydra/project-id", 128) : NULL;
    bool known = recorded && valid_id(recorded, "project_") && !f_copy(id, 64, recorded);
    free(common); free(recorded);
    return known;
}
char *f_head_field(const struct f_head *head, const char *name) {
    char *value = f_read_line(head->directory, name, FIELD_LIMIT);
    return value ? value : calloc(1, 1);
}

typedef bool (*head_test)(const struct f_head *head, const char *wanted);
static bool field_is(const struct f_head *head, const char *name, const char *wanted) {
    char *value = f_head_field(head, name); bool same = value && !strcmp(value, wanted);
    free(value);
    return same;
}
static bool has_branch(const struct f_head *head, const char *branch) { return field_is(head, "branch", branch); }
static bool runs_session(const struct f_head *head, const char *session) {
    const char *const active[] = {"running", "headless", "stopping", NULL};
    char *state = f_head_field(head, "desired-state"); bool runs = state && f_listed(active, state);
    free(state);
    return runs && !field_is(head, "branch", "") && field_is(head, "session", session);
}
static int only_heads(const struct dirent *entry) { return valid_id(entry->d_name, "head_"); }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
static bool find(struct f_head *head, head_test test, const char *wanted) {
    char heads[F_PATH]; struct dirent **entries; int count; bool found = false;
    if (!f_project_id(head->project) || f_format(heads, sizeof(heads), "%s/projects/%s/heads", f_state_root(), head->project) ||
        (count = scandir(heads, &entries, only_heads, by_name)) < 0) return false;
    for (int i = 0; i < count; i++) {
        found = found || (!f_copy(head->id, sizeof(head->id), entries[i]->d_name) &&
            !f_path(head->directory, sizeof(head->directory), heads, head->id) && test(head, wanted));
        free(entries[i]);
    }
    free(entries);
    return found;
}
bool f_head_of_branch(const char *branch, struct f_head *head) { return *branch && find(head, has_branch, branch); }
char *f_branch_of_session(const char *session) {
    struct f_head head;
    return *session && find(&head, runs_session, session) ? f_head_field(&head, "branch") : NULL;
}
char *f_own_branch(void) {
    char *argv[] = {(char *)"tmux", (char *)"display-message", (char *)"-p", (char *)"#{session_name}", NULL};
    const char *inside = getenv("TMUX"); char *session = inside && *inside ? asked(argv) : NULL, *branch;
    branch = session ? f_branch_of_session(session) : NULL;
    free(session);
    return branch;
}
