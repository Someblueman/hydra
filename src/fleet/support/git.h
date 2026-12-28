#ifndef HYDRA_FLEET_SUPPORT_GIT_H
#define HYDRA_FLEET_SUPPORT_GIT_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdio.h>
#include <sys/types.h>

/* Git in a worktree, whatever repository the environment names. Without a tree
 * (NULL) it is that of the working directory. */
struct git { pid_t pid; FILE *out; };
/* Its output is read from out; what it complains about goes to errors, a
 * descriptor, or nowhere (-1). */
HYDRA_MUST_USE bool git_open(struct git *git, const char *tree, int errors, const char *const args[]);
/* The same with an index and a store for new objects of its own, so that the
 * repository, whose objects are in others, is only read. */
struct git_own { char index[F_PATH], objects[F_PATH], others[F_PATH]; };
/* Makes both in the directory scratch, the index as a copy of the tree's. */
HYDRA_MUST_USE bool git_own_start(struct git_own *own, const char *tree, const char *scratch);
HYDRA_MUST_USE bool git_open_own(struct git *git, const char *tree, const struct git_own *own, int errors, const char *const args[]);
/* Its exit status. */
int git_close(struct git *git);
int git_run(const char *tree, int errors, const char *const args[]);
/* The same with its output in a new private file; -1 when that failed. */
int git_save(const char *tree, const char *file, int errors, const char *const args[]);
/* The first line of its output, to free, or NULL when it failed. */
char *git_answer(const char *tree, const char *const args[]);
#endif
