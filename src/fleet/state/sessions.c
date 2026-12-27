#include "fleet/state/sessions.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

static bool ours(const char *project, const char *head) {
    char directory[F_PATH];
    if (!*project) return true;
    return f_valid_id(head, "head_") && !f_format(directory, sizeof(directory), "%s/projects/%s/heads/%s", f_state_root(), project, head) &&
        f_present(directory) == F_FOUND;
}
/* Names are kept one per line, with a newline before the first. */
void f_sessions_load(struct f_sessions *sessions, const char *project) {
    char *list[] = {(char *)"tmux", (char *)"list-sessions", (char *)"-F", (char *)"#{session_name}:#{@hydra_head}", NULL};
    char *current[] = {(char *)"tmux", (char *)"display-message", (char *)"-p", (char *)"#{session_name}", NULL};
    struct f_capture cap = {0}; struct hydra_text names = {0}; char *rest = NULL;
    hydra_text_add(&names, "\n");
    if (!f_run(list, NULL, 0, 10, &cap) && !cap.status && cap.out)
        for (char *line = strtok_r(cap.out, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
            char *head = strchr(line, ':');
            if (head) *head++ = '\0';
            if (*line && (!head || !*head || ours(project, head))) hydra_text_format(&names, "%s\n", line);
        }
    f_capture_free(&cap);
    sessions->names = hydra_text_take(&names);
    sessions->current = f_answer_line(current);
}
void f_sessions_free(struct f_sessions *sessions) {
    free(sessions->names); free(sessions->current);
    *sessions = (struct f_sessions){0};
}
bool f_sessions_has(const struct f_sessions *sessions, const char *name) {
    size_t length = strlen(name);
    if (!length || !sessions->names) return false;
    for (const char *at = strstr(sessions->names, name); at; at = strstr(at + 1, name))
        if (at[-1] == '\n' && at[length] == '\n') return true;
    return false;
}
