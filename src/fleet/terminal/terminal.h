#ifndef HYDRA_FLEET_TERMINAL_TERMINAL_H
#define HYDRA_FLEET_TERMINAL_TERMINAL_H
#include "fleet/list/list.h"

/* The commands around the terminals of heads that run already. They keep the
 * caller's locale, which tmux draws with. */
int switch_command(int argc, char **argv);
int cycle_layout_command(int argc, char **argv);
int tail_command(int argc, char **argv);
int broadcast_command(int argc, char **argv);
int wait_idle_command(int argc, char **argv);
int group_command(int argc, char **argv);
int dashboard_command(int argc, char **argv);
int dashboard_exit_command(int argc, char **argv);
/* hydra fleet-local, for a head of this computer that another one acts on */
int fleet_local_command(int argc, char **argv);

/* --- rows.c --- */

/* list_load, which says so when it fails. */
HYDRA_MUST_USE bool rows_load(struct list_heads *list, const char *group);
/* Whether the head has a terminal on record, and whether tmux has it. */
bool row_has_terminal(const struct list_row *row);
bool row_open(const struct list_row *row);
/* Shows a session of this project until the user leaves it; says why not. */
HYDRA_MUST_USE bool session_show(const char *session, const char *project);
/* What the session's current pane shows, to free, with the given number of
 * lines before it; NULL when tmux does not say. */
char *session_text(const char *session, long long lines);
#endif
