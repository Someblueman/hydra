#include "fleet/terminal/terminal.h"
#include "fleet/head/start.h"
#include "fleet/support/files.h"
#include <stdio.h>
#include <string.h>

bool rows_load(struct list_heads *list, const char *group) {
    if (list_load(list, group)) return true;
    fputs("Error: the heads could not be read\nNext: run hydra state verify\n", stderr);
    list_free(list);
    return false;
}
bool row_has_terminal(const struct list_row *row) { return !row->headless && strcmp(row->session, "-") != 0; }
bool row_open(const struct list_row *row) { return row_has_terminal(row) && row->active; }
bool session_show(const char *session, const char *project) {
    if (f_session_there(session, project)) return terminal_show(session);
    fprintf(stderr, "Error: Session does not exist: %s\n", session);
    return false;
}
char *session_text(const char *session, long long lines) {
    char target[F_TMUX_TARGET], start[32];
    if (!f_session_target(session, target) || f_format(start, sizeof(start), "-%lld", lines)) return NULL;
    return terminal_text((const char *const[]){"capture-pane", "-t", target, "-p", "-S", lines ? start : "0", NULL});
}
