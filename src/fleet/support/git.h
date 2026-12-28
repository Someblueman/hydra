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
/* Its exit status. */
int git_close(struct git *git);
int git_run(const char *tree, int errors, const char *const args[]);
/* The first line of its output, to free, or NULL when it failed. */
char *git_answer(const char *tree, const char *const args[]);
#endif
