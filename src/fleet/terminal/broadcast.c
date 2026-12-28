#include "fleet/terminal/terminal.h"
#include "fleet/head/start.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra broadcast: types a line into the shells of the heads. */

static const struct f_caller by = {.command = "broadcast"};
#define USAGE "run hydra broadcast [-g|--group <name>] [--pane <target>] [--force] <command>"

struct broadcast { const char *group, *pane; bool force; char *line; size_t sent, failed; };

/* What runs in tmux's current window, one pane a line. The first pane is the
 * agent's while an agent runs in it, or a program that is no shell in a head
 * that was started with an agent: that may be the agent under another name.
 * False when that is the only pane. */
static bool shell_pane(const struct list_row *row, char place[64]) {
    static const char *const shells[] = {"sh", "bash", "dash", "zsh", "fish", "-sh", "-bash", "-dash", "-zsh", "-fish", NULL};
    static const char *const agents[] = {"claude", "codex", "cursor", "cursor-agent", "agy", "opencode", "copilot", "aider", "gemini", NULL};
    char target[F_TMUX_TARGET], *text, *rest = NULL; bool found = false, agent = false;
    if (!f_session_target(row->session, target)) return false;
    text = terminal_text((const char *const[]){"list-panes", "-t", target, "-F", "#{window_index}.#{pane_index} #{pane_current_command}", NULL});
    if (!text || !*text) { free(text); return false; }
    for (char *line = strtok_r(text, "\n", &rest); line && !found; line = strtok_r(NULL, "\n", &rest)) {
        char *command = line + strcspn(line, " "); bool shell;
        if (*command) *command++ = '\0';
        shell = f_listed(shells, command);
        if (!strcmp(line, "0.0") && (f_listed(agents, command) || (!shell && strcmp(row->profile, "-") != 0))) agent = true;
        else if (shell) found = !f_copy(place, 64, line);
    }
    free(text);
    return found || (!agent && !f_copy(place, 64, "0.0"));
}
enum choice { SEND, OTHER_SESSION, NO_SHELL };
/* The pane as the user names it, "session:window.pane". */
static enum choice choose_pane(const struct broadcast *b, const struct list_row *row, char pane[F_TMUX_TARGET]) {
    char place[64]; const char *colon = strchr(b->pane, ':'), *in = b->pane; size_t length = strlen(row->session);
    if (colon) {
        if ((size_t)(colon - b->pane) != length || strncmp(b->pane, row->session, length)) return OTHER_SESSION;
        in = colon + 1;
    } else if (!*in) {
        if (!shell_pane(row, place) && (!b->force || f_copy(place, sizeof(place), "0.0"))) return NO_SHELL;
        in = place;
    }
    return f_format(pane, F_TMUX_TARGET, "=%s:%s", row->session, in) ? NO_SHELL : SEND;
}
static void send(struct broadcast *b, const struct list_row *row) {
    char pane[F_TMUX_TARGET]; enum choice choice;
    if (!row_has_terminal(row)) { fprintf(stderr, "  Skipping %s: headless heads have no terminal pane\n", row->branch); return; }
    if (!row_open(row) || (choice = choose_pane(b, row, pane)) == OTHER_SESSION) return;
    if (choice == NO_SHELL) { fprintf(stderr, "  Skipping %s (%s): no shell pane (agent on :0.0; use --force or --pane)\n", row->branch, row->session); return; }
    printf("  Sending to %s (%s) via %s...\n", row->branch, row->session, pane + 1); (void)fflush(stdout);
    if (terminal_type(pane, b->line)) { b->sent++; return; }
    fprintf(stderr, "  Failed to send to %s (%s) via %s\n", row->branch, row->session, pane + 1);
    b->failed++;
}
static int send_all(struct broadcast *b) {
    struct list_heads list; int status = 1;
    if (!rows_load(&list, *b->group ? b->group : NULL)) return 1;
    if (!list.count && *b->group) printf("No sessions found in group '%s'\n", b->group);
    else if (!list.count) puts("No active sessions");
    else {
        if (*b->group) printf("Broadcasting to group '%s'...\n", b->group); else puts("Broadcasting to all sessions...");
        for (size_t i = 0; i < list.count; i++) send(b, &list.rows[i]);
        printf("Sent to %zu session(s)\n", b->sent);
        status = b->failed > 0;
    }
    list_free(&list);
    return status;
}
int broadcast_command(int argc, char **argv) {
    struct broadcast b = {.group = "", .pane = ""}; struct hydra_text line = {0}; int at = 0, taken, status;
    const struct f_option options[] = {{.name = "-g", .text = &b.group}, {.name = "--group", .text = &b.group}, {.name = "--pane", .text = &b.pane}, {.name = "--force", .flag = &b.force}, {.name = NULL}};
    for (; at < argc && argv[at][0] == '-' && strcmp(argv[at], "--") != 0; at += taken) if (!(taken = f_option_take(&by, options, argc - at, argv + at))) return 1;
    if (at < argc && !strcmp(argv[at], "--")) at++;
    for (int i = at; i < argc; i++) hydra_text_format(&line, "%s%s", i > at ? " " : "", argv[i]);
    if (!(b.line = hydra_text_take(&line))) return 1;
    if (*b.line) status = send_all(&b);
    else { (void)f_say_no(&by, "invalid_input", USAGE, "Command required"); status = 1; }
    free(b.line);
    return status;
}
