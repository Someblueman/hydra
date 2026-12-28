#ifndef HYDRA_FLEET_WORKTREE_DISK_USAGE_H
#define HYDRA_FLEET_WORKTREE_DISK_USAGE_H
#include <stdbool.h>

/* The disk space of everything at a path, in KiB, as du -sk counts it: the
 * blocks of every file and directory, nothing behind a symbolic link, and a
 * file with several names once. Each call counts for itself, so a file that
 * two worktrees share is in the size of both.
 *
 * False when something could not be read, or when seconds is not 0 and the
 * walk took longer; kib then holds what was counted. */
bool disk_usage(const char *path, unsigned seconds, unsigned long long *kib);
#endif
