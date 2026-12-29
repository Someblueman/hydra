#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "hydra_tmux.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FIELD_LIMIT 65536U

bool f_valid_id(const char *id, const char *kind) {
    size_t length = strlen(kind), rest = strlen(id);
    if (rest <= length || rest >= 64 || strncmp(id, kind, length)) return false;
    return strspn(id + length, "0123456789abcdef") == rest - length;
}
static char *answer_of(char *const argv[]) {
    struct f_capture cap = {0}; char *answer = NULL;
    if (!f_run(argv, NULL, 0, 5, &cap) && !cap.status) { answer = cap.out; cap.out = NULL; }
    f_capture_free(&cap);
    return answer;
}
char *f_answer_line(char *const argv[]) {
    char *answer = answer_of(argv);
    if (answer) answer[strcspn(answer, "\r\n")] = '\0';
    return answer;
}
char *f_answer_path(char *const argv[]) {
    char *answer = answer_of(argv); size_t length = answer ? strlen(answer) : 0;
    if (length && answer[length - 1] == '\n') answer[length - 1] = '\0';
    return answer;
}
bool f_project_id(char id[64]) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL};
    char *common = f_answer_path(argv), *recorded = common ? f_read_line(common, "hydra/project-id", 128) : NULL;
    bool known = recorded && f_valid_id(recorded, "project_") && !f_copy(id, 64, recorded);
    free(common); free(recorded);
    return known;
}
bool f_project_directory(char directory[F_PATH], char project[64]) {
    struct stat info;
    return f_project_id(project) && !f_format(directory, F_PATH, "%s/projects/%s", f_state_root(), project) && !stat(directory, &info) && S_ISDIR(info.st_mode);
}
char *f_head_field(const struct f_head *head, const char *name) {
    char *value = f_read_line(head->directory, name, FIELD_LIMIT);
    return value ? value : calloc(1, 1);
}

static bool field_is(const struct f_head *head, const char *name, const char *wanted) {
    char *value = f_head_field(head, name); bool same = value && !strcmp(value, wanted);
    free(value);
    return same;
}
static int only_heads(const struct dirent *entry) { return f_valid_id(entry->d_name, "head_"); }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
static bool row_load(struct f_head_row *row, const char *project, const char *directory, const char *id) {
    return !f_copy(row->head.project, sizeof(row->head.project), project) && !f_copy(row->head.id, sizeof(row->head.id), id) &&
        !f_path(row->head.directory, sizeof(row->head.directory), directory, id) && (row->branch = f_head_field(&row->head, "branch"));
}
bool f_heads_load(struct f_heads *heads) {
    char directory[F_PATH]; struct dirent **entries; int count;
    *heads = (struct f_heads){0};
    if (!f_project_id(heads->project) || f_format(directory, sizeof(directory), "%s/projects/%s/heads", f_state_root(), heads->project)) return false;
    if ((count = scandir(directory, &entries, only_heads, by_name)) < 0) return false;
    heads->rows = calloc(count ? (size_t)count : 1U, sizeof(*heads->rows));
    for (int i = 0; i < count; i++) {
        if (heads->rows && row_load(&heads->rows[heads->count], heads->project, directory, entries[i]->d_name)) heads->count++;
        free(entries[i]);
    }
    free(entries);
    return heads->rows != NULL;
}
void f_heads_free(struct f_heads *heads) {
    for (size_t i = 0; i < heads->count; i++) free(heads->rows[i].branch);
    free(heads->rows);
    *heads = (struct f_heads){0};
}
const struct f_head *f_heads_find(const struct f_heads *heads, const char *branch) {
    for (size_t i = 0; *branch && i < heads->count; i++) if (!strcmp(heads->rows[i].branch, branch)) return &heads->rows[i].head;
    return NULL;
}
bool f_head_listed(const struct f_head_row *row) {
    static const char *const active[] = {"running", "headless", "stopping", NULL};
    char *state = f_head_field(&row->head, "desired-state"); bool listed = state && row->branch && *row->branch && f_listed(active, state);
    free(state);
    return listed && !field_is(&row->head, "session", "");
}
bool f_head_of_branch(const char *branch, struct f_head *head) {
    struct f_heads heads; const struct f_head *found = f_heads_load(&heads) ? f_heads_find(&heads, branch) : NULL; bool known = found != NULL;
    if (known) *head = *found;
    f_heads_free(&heads);
    return known;
}
bool f_head_set(const struct f_head *head, const char *branch, const char *name, const char *value) {
    char lock[96]; bool done;
    if (f_format(lock, sizeof(lock), "state_%s", head->project) || !f_lock(lock, "head state mutation")) return false;
    done = f_record_is(head->directory, "branch", branch) && f_record_put(head->directory, name, value);
    f_unlock(lock);
    return done;
}
bool f_head_put(const char *branch, const char *name, const char *value) {
    struct f_head head;
    return f_head_of_branch(branch, &head) && f_head_set(&head, branch, name, value);
}
char *f_branch_of_session(const char *session) {
    struct f_heads heads; char *branch = NULL;
    if (*session && f_heads_load(&heads)) {
        for (size_t i = 0; i < heads.count && !branch; i++)
            if (f_head_listed(&heads.rows[i]) && field_is(&heads.rows[i].head, "session", session)) { branch = heads.rows[i].branch; heads.rows[i].branch = NULL; }
        f_heads_free(&heads);
    }
    return branch;
}
char *f_own_branch(void) {
    struct tmux_call call = tmux_ask(NULL, TMUX_SESSION_NAME); char *session = tmux_inside() ? f_answer_line(tmux_argv(&call)) : NULL, *branch;
    branch = session ? f_branch_of_session(session) : NULL;
    free(session);
    return branch;
}
