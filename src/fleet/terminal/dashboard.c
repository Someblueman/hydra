#define _XOPEN_SOURCE 700
#include "fleet/terminal/dashboard.h"
#include "fleet/head/start.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const struct f_caller by = {.command = "dashboard"};

static void on_stop(int number) { f_stopped = number; }
static const char *setting(const char *name, const char *usual) { const char *value = getenv(name); return value && *value ? value : usual; }

/* --- opening --- */

static void add_quoted(struct hydra_text *text, const char *before, const char *value) {
    char *quoted = f_quote(value);
    hydra_text_add(text, before);
    if (quoted) hydra_text_add(text, quoted); else text->failed = true;
    free(quoted);
}
/* q in the dashboard closes it. tmux runs the command with its own environment
 * and directory, so the project and HYDRA_HOME travel with it; and it reads the
 * command inside double quotes and expands "#" formats. */
static void bind_quit(const char *directory) {
    struct hydra_text command = {0}, bound = {0}; char *plain, *whole;
    add_quoted(&command, "cd ", directory); add_quoted(&command, " && HYDRA_HOME=", f_home); add_quoted(&command, " ", f_hydra);
    hydra_text_add(&command, " dashboard-exit");
    if (!(plain = hydra_text_take(&command))) return;
    hydra_text_add(&bound, "run-shell \"");
    for (const char *at = plain; *at; at++) hydra_text_format(&bound, "%s%c", strchr("\\\"$", *at) ? "\\" : *at == '#' ? "#" : "", *at);
    hydra_text_add(&bound, "\"");
    if ((whole = hydra_text_take(&bound)))
        (void)terminal_do((const char *const[]){"bind-key", "-T", "root", "q", "if-shell", "[ \"#{session_name}\" = \"" DASHBOARD "\" ]", whole, "send-keys q", NULL});
    free(plain); free(whole);
}
static bool open_dashboard(const char *project) {
    char directory[F_PATH];
    if (f_session_there(DASHBOARD, project)) { fputs("Error: Dashboard session already exists\nNext: run 'hydra dashboard-exit' to restore its panes and close it\n", stderr); return false; }
    if (!getcwd(directory, sizeof(directory)) || !terminal_do((const char *const[]){"new-session", "-d", "-s", DASHBOARD, "-c", directory, NULL})) {
        fputs("Error: tmux could not open the dashboard session\nNext: run hydra doctor\n", stderr);
        return false;
    }
    if (!getenv("HYDRA_DISABLE_HOTKEYS")) bind_quit(directory);
    return true;
}

/* --- collecting --- */

static size_t lines_of(const char *text) {
    size_t count = 0;
    for (; *text; text++) if (*text == '\n') count++;
    return count;
}
/* tmux can be busy with another pane for a moment. */
static bool join(const char *pane) {
    long tries = strtol(setting("HYDRA_DASHBOARD_JOIN_RETRIES", "3"), NULL, 10);
    for (long i = 0; !f_stopped; i++) {
        if (terminal_do((const char *const[]){"join-pane", "-s", pane, "-t", DASHBOARD_TARGET, NULL})) return true;
        if (i >= tries) return false;
        f_pause(100);
    }
    return false;
}
/* The place goes on record at once: a command that is killed now leaves panes
 * that dashboard-exit can bring back. */
static bool collect_pane(const struct list_row *row, const char *pane, const char *window) {
    struct moved_pane moved = {pane, row->session, window, row->branch};
    if (!join(pane)) { fprintf(stderr, "Warning: Failed to collect pane from session '%s'\n", row->session); return false; }
    /* The space is shared out again, or the next pane has no room. */
    (void)terminal_do((const char *const[]){"select-layout", "-t", DASHBOARD_TARGET, "tiled", NULL});
    if (!moved_add(&moved)) { moved_back(&moved, ""); return false; }
    (void)terminal_do((const char *const[]){"select-pane", "-t", pane, "-T", row->branch, NULL});
    return true;
}
/* The last pane always stays: a session without one is gone. */
static size_t collect_session(const struct list_row *row, size_t most) {
    char target[F_TMUX_TARGET], *panes, *rest = NULL; size_t left, collected = 0;
    if (!row_open(row) || !f_session_target(row->session, target)) return 0;
    if (!(panes = terminal_text((const char *const[]){"list-panes", "-s", "-t", target, "-F", "#{pane_id} #{window_id}", NULL}))) return 0;
    left = lines_of(panes);
    for (char *line = strtok_r(panes, "\n", &rest); line && left > 1 && collected < most && !f_stopped; line = strtok_r(NULL, "\n", &rest)) {
        char *window = strchr(line, ' ');
        if (!window) continue;
        *window++ = '\0';
        if (collect_pane(row, line, window)) { collected++; left--; }
    }
    free(panes);
    return collected;
}
static bool collect(const struct list_heads *list, size_t most) {
    size_t collected = 0;
    if (!moved_start()) { fputs("Error: the panes' places could not be saved in HYDRA_HOME\nNext: check its free space and permissions\n", stderr); return false; }
    for (size_t i = 0; i < list->count && !f_stopped; i++) collected += collect_session(&list->rows[i], most);
    if (!collected) { fputs("Error: No panes could be collected\nNext: the dashboard shows panes beside a session's last one; split a pane of a head\n", stderr); return false; }
    printf("Collected %zu panes for dashboard\n", collected);
    return true;
}
static void arrange(void) {
    char *panes = terminal_text((const char *const[]){"list-panes", "-t", DASHBOARD_TARGET, NULL}), name[64]; size_t count = panes ? lines_of(panes) : 0;
    const char *layout = count == 2 ? "even-horizontal" : count == 3 ? "main-horizontal" : "tiled";
    free(panes);
    if (count > 1) (void)terminal_do((const char *const[]){"select-layout", "-t", DASHBOARD_TARGET, layout, NULL});
    if (count == 3) (void)terminal_do((const char *const[]){"resize-pane", "-t", DASHBOARD_TARGET ".0", "-y", "20", NULL});
    if (!f_format(name, sizeof(name), "Hydra Dashboard (%zu heads)", count)) (void)terminal_do((const char *const[]){"rename-window", "-t", DASHBOARD_TARGET, name, NULL});
}

/* --- hydra dashboard --- */

static bool how_many(const char *asked, size_t *most) {
    const char *value = *asked ? asked : setting("HYDRA_DASHBOARD_PANES_PER_SESSION", "1");
    bool number = strlen(value) < 9 && strspn(value, "0123456789") == strlen(value), all = !strcmp(value, "all") || !strcmp(value, "ALL");
    *most = all ? SIZE_MAX : number ? (size_t)strtoul(value, NULL, 10) : 1;
    return all || number || !*asked || f_say_no(&by, "invalid_input", "run hydra dashboard [--panes-per-session N|all]", "--panes-per-session must be a number or all");
}
static size_t open_count(const struct list_heads *list) {
    size_t count = 0;
    for (size_t i = 0; i < list->count; i++) count += row_open(&list->rows[i]);
    return count;
}
static bool fill(const struct list_heads *list, size_t most) {
    if (!collect(list, most) || f_stopped) return false;
    arrange();
    puts("\nDashboard created successfully!\nControls:\n  q - Exit dashboard and restore panes\n  Ctrl+C - Force exit (emergency cleanup)\n\nSwitching to dashboard...");
    (void)fflush(stdout);
    f_pause(1000);
    return !f_stopped;
}
/* Outside tmux the dashboard is shown until the user leaves it, and the panes
 * go back then. Inside, or without showing it, it has only just opened: q or
 * dashboard-exit restores them. */
static int run(const struct list_heads *list, size_t most) {
    static const int signals[] = {SIGINT, SIGTERM, SIGHUP}; struct sigaction stop = {.sa_handler = on_stop}; int stopped; bool stays = false, done;
    if (!open_dashboard(list->heads.project)) return 1;
    (void)sigemptyset(&stop.sa_mask);
    for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); i++) (void)sigaction(signals[i], &stop, NULL);
    done = fill(list, most);
    if (done && *setting("HYDRA_DASHBOARD_NO_ATTACH", "")) { fputs("Attach suppressed by HYDRA_DASHBOARD_NO_ATTACH=1\n", stderr); stays = true; }
    else if (done) { done = terminal_show(DASHBOARD); stays = done && *setting("TMUX", ""); }
    /* What was stopped is over; closing it runs to its end. */
    stopped = f_stopped; f_stopped = 0;
    if (!stays) dashboard_close(list->heads.project);
    return stopped ? 128 + stopped : !done;
}
int dashboard_command(int argc, char **argv) {
    const char *asked = ""; size_t most, open; struct list_heads list; int status = 1;
    const struct f_option options[] = {{.name = "-p", .text = &asked}, {.name = "--panes-per-session", .text = &asked}, {.name = NULL}};
    if (!f_options(&by, options, argc, argv) || !how_many(asked, &most) || !terminal_ready() || !rows_load(&list, NULL)) return 1;
    open = open_count(&list);
    if (!open) printf("No active Hydra sessions found\nUse '%s\n", list.any ? "hydra regenerate' to restore sessions" : "hydra spawn <branch>' to create sessions first");
    else { printf("Creating dashboard for %zu active sessions...\n", open); (void)fflush(stdout); status = run(&list, most); }
    list_free(&list);
    return status;
}

/* --- hydra dashboard-exit --- */

static bool show_first(const struct list_heads *list) {
    for (size_t i = 0; i < list->count; i++) {
        const struct list_row *row = &list->rows[i];
        if (!row_open(row)) continue;
        printf("Switching to session '%s' (%s)\n", row->session, row->branch); (void)fflush(stdout);
        return terminal_show(row->session);
    }
    if (*setting("TMUX", "")) (void)terminal_do((const char *const[]){"detach-client", NULL});
    return true;
}
int dashboard_exit_command(int argc, char **argv) {
    struct list_heads list; char project[64] = ""; bool closed;
    if (argc) { (void)f_say_no(&(struct f_caller){.command = "dashboard-exit"}, "invalid_input", "run hydra dashboard-exit", "Unexpected argument '%s'", argv[0]); return 1; }
    puts("Exiting dashboard and restoring panes..."); (void)fflush(stdout);
    if (!f_project_id(project)) *project = '\0';
    if (!dashboard_close(project) || !rows_load(&list, NULL)) return 1;
    closed = show_first(&list);
    list_free(&list);
    return !closed;
}
