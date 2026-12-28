#ifndef HYDRA_FLEET_STATE_PROJECT_H
#define HYDRA_FLEET_STATE_PROJECT_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* The project of the working directory: its checkout, what the user set for it
 * on this computer (<git common directory>/hydra) and its records. */

/* A new ID: "head_" or another kind and 20 hexadecimal digits. seed says what
 * it is for; no two calls give the same. */
HYDRA_MUST_USE bool f_id_new(const char *kind, const char *seed, char id[64]);
/* The top of the checkout the user is in; says when there is none. */
HYDRA_MUST_USE bool f_project_checkout(char root[F_PATH]);
/* A setting such as "worktree-root", to free; "" when it is not set. */
char *f_project_setting(const char *name);
/* Changes it, or with NULL takes it away. */
HYDRA_MUST_USE bool f_project_set(const char *name, const char *value);
/* The project's ID, which is given now when it has none, and its records. */
HYDRA_MUST_USE bool f_project_ready(const char *root, char id[64]);
/* Where the project's checkout is, as recorded; "" when it is not. */
void f_project_root(const char *id, char root[F_PATH]);
/* Where worktrees go when the user names no other directory: beside the
 * checkout. */
HYDRA_MUST_USE bool f_project_trees(const char *root, const char *project, char path[F_PATH]);
/* Where the worktree of a head goes. */
HYDRA_MUST_USE bool f_project_tree(const char *project, const char *head, char path[F_PATH]);
#endif
