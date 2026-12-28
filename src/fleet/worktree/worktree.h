#ifndef HYDRA_FLEET_WORKTREE_WORKTREE_H
#define HYDRA_FLEET_WORKTREE_WORKTREE_H
#include <stdbool.h>

/* hydra gc, and its part that expires the context packs and archives of heads:
 * it looks for them without a lock, and deletes one only with the context and
 * the integration lock of its head, after it looked at it again. */
int gc_command(int argc, char **argv);
int gc_archives(bool apply, long long days);
/* hydra du. */
int du_command(int argc, char **argv);
/* hydra worktree doctor. */
int worktree_command(int argc, char **argv);
/* What the control centre shows of leftover worktrees. */
int leftover_rows_command(int argc, char **argv);
#endif
