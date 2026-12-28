#define _XOPEN_SOURCE 700
#include "fleet/terminal/dashboard.h"
#include "fleet/head/start.h"
#include "fleet/support/files.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The borrowed panes, one a line: pane, session, window, branch. */

static bool record(char path[F_PATH]) { return !f_path(path, F_PATH, f_home, ".dashboard_restore"); }
bool moved_start(void) { char path[F_PATH]; return record(path) && !f_write(path, "", 0, true); }
static void add_line(struct hydra_text *text, const struct moved_pane *moved) { hydra_text_format(text, "%s %s %s %s\n", moved->pane, moved->session, moved->window, moved->branch); }
bool moved_add(const struct moved_pane *moved) {
    char path[F_PATH], *line; struct hydra_text text = {0}; int file; bool done;
    if (!record(path) || (file = open(path, O_WRONLY | O_APPEND | O_CLOEXEC)) < 0) return false;
    add_line(&text, moved); line = hydra_text_take(&text);
    done = line && !f_append(file, line, strlen(line), false);
    free(line);
    return !close(file) && done;
}
bool moved_back(const struct moved_pane *moved, const char *project) {
    char target[F_TMUX_TARGET];
    if (!f_session_there(moved->session, project) || !terminal_target(moved->session, moved->window, target)) return false;
    if (terminal_do((const char *const[]){"join-pane", "-d", "-s", moved->pane, "-t", target, NULL})) return true;
    return f_session_target(moved->session, target) && terminal_do((const char *const[]){"break-pane", "-d", "-s", moved->pane, "-t", target, NULL});
}
static bool read_line(char *line, struct moved_pane *moved) {
    char *rest = NULL;
    moved->pane = strtok_r(line, " ", &rest); moved->session = strtok_r(NULL, " ", &rest); moved->window = strtok_r(NULL, " ", &rest); moved->branch = rest;
    return moved->window && rest;
}
/* Whether one of the lines is exactly this. */
static bool has_line(const char *text, const char *line) {
    size_t length = strlen(line);
    for (const char *at = text; at; at = strchr(at, '\n'), at = at ? at + 1 : NULL) if (!strncmp(at, line, length) && (at[length] == '\n' || !at[length])) return true;
    return false;
}
struct restored { size_t done, failed; struct hydra_text left; };
static void restore(char *lines, const char *project, struct restored *so_far) {
    char *rest = NULL, *running = terminal_text((const char *const[]){"list-panes", "-a", "-F", "#{pane_id}", NULL});
    for (char *line = strtok_r(lines, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        struct moved_pane moved;
        /* What ran in the pane may have ended meanwhile. */
        if (!read_line(line, &moved) || !running || !has_line(running, moved.pane)) continue;
        if (moved_back(&moved, project)) { so_far->done++; continue; }
        fprintf(stderr, "Warning: Failed to restore pane for branch '%s' to session '%s'\n", moved.branch, moved.session);
        add_line(&so_far->left, &moved); so_far->failed++;
    }
    free(running);
}
static bool restore_all(const char *project) {
    char path[F_PATH], *lines, *left; struct restored so_far = {0};
    if (!record(path) || f_present(path) == F_MISSING) return true;
    if (!(lines = f_read(path, F_LIMIT))) { fprintf(stderr, "Error: %s cannot be read\n", path); return false; }
    restore(lines, project, &so_far);
    free(lines);
    if (so_far.done) printf("Restored %zu panes to original sessions\n", so_far.done);
    left = hydra_text_take(&so_far.left);
    if (so_far.failed) {
        if (!left || f_write(path, left, strlen(left), true)) fprintf(stderr, "Warning: %s could not be updated\n", path);
        fprintf(stderr, "Warning: Failed to restore %zu panes\n", so_far.failed);
    } else (void)unlink(path);
    free(left);
    return !so_far.failed;
}
bool dashboard_close(const char *project) {
    if (!restore_all(project)) {
        fputs("The dashboard session '" DASHBOARD "' is kept because those panes are still running in it\nNext: finish or close them there, then run 'hydra dashboard-exit'\n", stderr);
        return false;
    }
    if (f_session_there(DASHBOARD, project)) (void)terminal_do((const char *const[]){"kill-session", "-t", DASHBOARD_TARGET, NULL});
    (void)terminal_do((const char *const[]){"unbind-key", "-T", "root", "q", NULL});
    return true;
}
