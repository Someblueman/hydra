#ifndef HYDRA_TUI_SNAPSHOT_H
#define HYDRA_TUI_SNAPSHOT_H
#include <stdbool.h>
#include <stdio.h>
struct store_location;

/* The local head snapshot without the hydra command (snapshot.c): Hydra's state
 * store is read in this process (store.h), live sessions come from one tmux
 * command, and the uncommitted-file count that is on screen from git.
 * Nothing here waits: begin starts a refresh and step is called until it has
 * ended. One snapshot value serves every refresh, because it remembers what
 * need not be asked again. */
struct native_snapshot;

/* hydra is the CLI asked for the rows it alone can produce (leftover
 * worktrees). */
struct native_snapshot *snapshot_new(const char *hydra);
void snapshot_free(struct native_snapshot *s);

/* Starts a refresh unless one is in flight. shown names the branch whose
 * uncommitted-file count is on screen (empty for none); the other heads keep
 * the count they had, or have none. NULL counts every head's. fresh reads the
 * count again whatever is known; otherwise a worktree in which nothing was
 * done is read every few seconds only. The whole refresh, commands included,
 * has budget_ms. */
void snapshot_begin(struct native_snapshot *s, const char *shown, bool fresh, long budget_ms);
bool snapshot_active(const struct native_snapshot *s);

/* Advances the refresh in flight. True once it has ended: *rows is then the
 * complete document, rewound and the caller's to close, or NULL when the
 * refresh failed (*timed_out says whether a command ran out of time). */
bool snapshot_step(struct native_snapshot *s, FILE **rows, bool *timed_out);

/* Stops the refresh in flight and its commands. */
void snapshot_cancel(struct native_snapshot *s);

/* What tmux said at the latest refresh that asked it, once: lines of
 * "session:" followed by the times, space separated, at which each of the
 * session's windows last produced output. The caller frees it; NULL when
 * nothing new arrived since the last call. */
char *snapshot_take_activity(struct native_snapshot *s);

/* Where the records are, once a refresh has located the repository; NULL
 * before that. */
const struct store_location *snapshot_where(const struct native_snapshot *s);

/* One refresh, waited for, printed to out: `hydra-tui --data`. Returns 0, or
 * 1 when the refresh failed. */
int snapshot_print(const char *hydra, FILE *out);
#endif
