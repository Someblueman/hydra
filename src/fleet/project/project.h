#ifndef HYDRA_FLEET_PROJECT_PROJECT_H
#define HYDRA_FLEET_PROJECT_PROJECT_H

/* hydra init: registers the repository, and trusts its .hydra when asked. */
int init_command(int argc, char **argv);
/* hydra path [<branch>]: where the head's worktree is. */
int path_command(int argc, char **argv);
#endif
