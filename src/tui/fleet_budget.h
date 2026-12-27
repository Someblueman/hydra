#ifndef HYDRA_FLEET_BUDGET_H
#define HYDRA_FLEET_BUDGET_H

/* Fleet visual data performs list and overview observations serially. Each
 * observation has a handshake and an action request, so four bounded remote
 * phases can occur before the adapter receives a complete snapshot. */
#define HYDRA_FLEET_TUI_REQUEST_SECONDS 3U
#define HYDRA_FLEET_TUI_PHASES 4U
#define HYDRA_FLEET_TUI_CAPTURE_OVERHEAD_MS 1000L
#define HYDRA_FLEET_TUI_CAPTURE_BUDGET_MS \
    ((long)HYDRA_FLEET_TUI_PHASES * (long)HYDRA_FLEET_TUI_REQUEST_SECONDS * 1000L + \
     HYDRA_FLEET_TUI_CAPTURE_OVERHEAD_MS)

/* The control centre requests fresh observations this often. */
#define HYDRA_TUI_REFRESH_SECONDS 2L
/* The remote observation runs beside the local one at the same cadence; it
 * waits longer when no host is registered and after a failed attempt. */
#define HYDRA_TUI_REMOTE_IDLE_SECONDS 30L
#define HYDRA_TUI_REMOTE_RETRY_SECONDS 5L

/* Local state observation is one transaction: the read of the state store
 * with the tmux, git and CLI commands it starts. Keep startup and refresh
 * bounded. (The value dates from the shell reader, whose ten-head snapshot
 * needed it; the store read takes milliseconds, and the bound is now what a
 * command that does not answer costs.) */
#define HYDRA_TUI_LOCAL_CAPTURE_BUDGET_MS 10000L
/* What one worktree's git status may take of that. One that takes longer
 * keeps the count it had and is asked again after this many refreshes. */
#define HYDRA_TUI_DIFF_BUDGET_MS 2500L
#define HYDRA_TUI_DIFF_REST 15U

#endif
