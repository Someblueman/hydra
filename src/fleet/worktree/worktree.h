#ifndef HYDRA_FLEET_WORKTREE_WORKTREE_H
#define HYDRA_FLEET_WORKTREE_WORKTREE_H

/* The part of hydra gc that expires the context packs and archives of heads:
 * <0|1 delete them> <age in days>. It looks for them without a lock, and
 * deletes one only with the context and the integration lock of its head,
 * after it looked at it again. */
int gc_archives_command(int argc, char **argv);
/* hydra du. Standard input holds the leftover worktrees as rows of
 * worktree_orphan_rows (lib/worktree_ops.sh), the one place that decides what
 * is a leftover, for gc and doctor too. */
int du_command(int argc, char **argv);
#endif
