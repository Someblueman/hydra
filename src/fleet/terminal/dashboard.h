#ifndef HYDRA_FLEET_TERMINAL_DASHBOARD_H
#define HYDRA_FLEET_TERMINAL_DASHBOARD_H
#include "fleet/terminal/terminal.h"

/* hydra dashboard borrows panes of the heads' sessions and shows them in one.
 * Where each came from is kept in HYDRA_HOME until it is back. */
#define DASHBOARD "hydra-dashboard"
#define DASHBOARD_TARGET "=" DASHBOARD ":"

/* --- moved.c --- */

struct moved_pane { const char *pane, *session, *window, *branch; };
/* Starts an empty record of the borrowed panes, and adds one. */
HYDRA_MUST_USE bool moved_start(void);
HYDRA_MUST_USE bool moved_add(const struct moved_pane *moved);
/* Puts a pane back into the window it came from, or into one of its own when
 * that is gone or has no room. */
bool moved_back(const struct moved_pane *moved, const char *project);
/* Puts all of them back and closes the dashboard. False when panes are left,
 * and the dashboard with them: closing it would end what runs in them. */
bool dashboard_close(const char *project);
#endif
