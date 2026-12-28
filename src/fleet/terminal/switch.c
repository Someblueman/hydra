#include "fleet/terminal/terminal.h"
#include "fleet/agent/agent.h"
#include "fleet/head/helper.h"
#include "fleet/head/start.h"
#include "fleet/support/caller.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- hydra switch --- */

static const struct f_caller by = {.command = "switch"};

static bool to_branch(const struct list_heads *list, const char *branch) {
    const struct f_head *head = f_heads_find(&list->heads, branch); char *session = head ? f_head_field(head, "session") : NULL, *mode = head ? f_head_field(head, "terminal-mode") : NULL; bool shown;
    if (!session || !*session) shown = f_say_no(&by, "not_found", "run hydra list", "No Hydra head found for branch '%s'", branch);
    else if (mode && !strcmp(mode, "headless")) shown = f_say_no(&by, "unavailable", "use hydra exec or hydra list", "Head '%s' is headless and has no attachable terminal", branch);
    else shown = session_show(session, list->heads.project);
    free(session); free(mode);
    return shown;
}
static const struct list_row *open_row(const struct list_heads *list, long long number) {
    for (size_t i = 0; i < list->count; i++) if (row_open(&list->rows[i]) && !--number) return &list->rows[i];
    return NULL;
}
/* A list to choose from by number. */
static int ask_number(const struct list_heads *list, long long count) {
    const struct list_row *row; char answer[64] = "", *word = answer; long long number;
    puts("Active sessions:");
    for (number = 1; (row = open_row(list, number)); number++) printf("%lld) %s (%s)\n", number, row->branch, row->session);
    printf("Select session (1-%lld): ", count); (void)fflush(stdout);
    if (!fgets(answer, sizeof(answer), stdin)) *answer = '\0';
    word += strspn(word, " \t"); word[strcspn(word, " \t\n")] = '\0';
    if (!*word || strspn(word, "0123456789") != strlen(word)) { fputs("Invalid selection: must be a number\n", stderr); return 1; }
    number = strtoll(word, NULL, 10);
    if (number < 1 || number > count) { fprintf(stderr, "Invalid selection: must be between 1 and %lld\n", count); return 1; }
    return !session_show(open_row(list, number)->session, list->heads.project);
}
/* fzf shows the branch, and beside it the session. */
static int ask_fzf(const struct list_heads *list, long long count) {
    char *argv[] = {(char *)"fzf", (char *)"--prompt=Switch to: ", (char *)"--height=10", (char *)"--with-nth=1", (char *)"--delimiter=\t", (char *)"--preview=echo {2}", NULL};
    struct hydra_text rows = {0}; char *input, *answer = NULL, *session; int status;
    for (long long i = 1; i <= count; i++) { const struct list_row *row = open_row(list, i); hydra_text_format(&rows, "%s\t%s\n", row->branch, row->session); }
    if (!(input = hydra_text_take(&rows))) return 1;
    status = helper_choose(argv, input, &answer);
    free(input);
    session = answer ? strchr(answer, '\t') : NULL;
    if (!status && session) { session++; session[strcspn(session, "\n")] = '\0'; status = !session_show(session, list->heads.project); }
    free(answer);
    return status;
}
static int choose(const struct list_heads *list) {
    const char *inside = getenv("TMUX"); long long count = 0; char *fzf; int status;
    if (!inside || !*inside) { fputs("Error: Not inside a tmux session\nNext: name the head, as in 'hydra switch <branch>'\n", stderr); return 1; }
    while (open_row(list, count + 1)) count++;
    if (!count) { puts("No active sessions found"); return 1; }
    fzf = agent_executable("fzf", false);
    status = fzf ? ask_fzf(list, count) : ask_number(list, count);
    free(fzf);
    return status;
}
int switch_command(int argc, char **argv) {
    struct list_heads list; int status = 1;
    if (argc > 1) { (void)f_say_no(&by, "invalid_input", "run hydra switch [branch]", "Expected at most one branch"); return 1; }
    if (!rows_load(&list, NULL)) return 1;
    if (!list.any) puts("No active Hydra heads to switch to");
    else status = argc ? !to_branch(&list, argv[0]) : choose(&list);
    list_free(&list);
    return status;
}

/* --- hydra cycle-layout --- */

/* Every layout starts from the first pane alone; the others are closed. */
static void lay_out(const char *first, bool dev, bool full) {
    static const char here[] = "#{pane_current_path}"; char *right;
    (void)terminal_do((const char *const[]){"kill-pane", "-a", "-t", first, NULL});
    if (!dev && !full) return;
    right = terminal_split(first, "-h", here);
    if (full && right) free(terminal_split(right, "-v", here));
    free(right);
    (void)terminal_do((const char *const[]){"select-pane", "-t", first, NULL});
}
int cycle_layout_command(int argc, char **argv) {
    const char *inside = getenv("TMUX"), *said; char *panes; size_t count = 0;
    (void)argv;
    if (argc) { (void)f_say_no(&(struct f_caller){.command = "cycle-layout"}, "invalid_input", "run hydra cycle-layout", "cycle-layout takes no arguments"); return 1; }
    if (!inside || !*inside) { fputs("Error: Not in a tmux session\n", stderr); return 1; }
    if (!(panes = terminal_text((const char *const[]){"list-panes", "-F", "#{pane_id}", NULL}))) { fputs("Error: tmux does not list the panes of this window\n", stderr); return 1; }
    for (const char *at = panes; (at = strchr(at, '\n')); at++) count++;
    panes[strcspn(panes, "\n")] = '\0';
    said = count == 1 ? "Layout: dev" : count == 2 ? "Layout: full" : "Layout: default";
    lay_out(panes, count == 1, count == 2);
    free(panes);
    (void)terminal_do((const char *const[]){"display-message", said, NULL});
    return 0;
}
