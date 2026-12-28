#ifndef HYDRA_FLEET_WORKTREE_WORKTREE_H
#define HYDRA_FLEET_WORKTREE_WORKTREE_H

/* The part of hydra gc that expires the context packs and archives of heads:
 * <0|1 delete them> <age in days>. It looks for them without a lock, and
 * deletes one only with the context and the integration lock of its head,
 * after it looked at it again. */
int gc_archives_command(int argc, char **argv);
#endif
