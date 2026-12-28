#ifndef HYDRA_TUI_WORKTREE_LOOK_H
#define HYDRA_TUI_WORKTREE_LOOK_H
#include "store.h"
#include <stdbool.h>
#include <time.h>

/* What tells, without asking git, that nothing was done in a head's worktree
 * through Hydra or by its agent since its uncommitted files were counted
 * (worktree_look.c). */
struct worktree_look {
    /* The worktree's index and HEAD, and the project's directory of
     * `hydra exec` runs. */
    struct store_stamp index, head, execs;
    /* A `hydra exec` run of the project was at work. */
    bool exec_open;
    /* The head's own records. */
    unsigned long long records;
    /* When the look was taken. */
    time_t wall;
    struct timespec taken;
};

/* Looks at a head's worktree now; before is the look its last count was taken
 * with, or all zero. */
void worktree_look(const struct store_head *head, const struct worktree_look *before, struct worktree_look *now);
/* True when nothing the look covers differs and no run was at work. */
bool worktree_look_same(const struct worktree_look *before, const struct worktree_look *now);
/* True when tmux's answer (snapshot_take_activity) says that a session's
 * windows printed nothing since a time. One it does not list has ended; an
 * answer without times says nothing, and is false. */
bool worktree_terminal_silent(const char *sessions, const char *session, time_t since);
#endif
