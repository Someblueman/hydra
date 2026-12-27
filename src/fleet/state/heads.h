#ifndef HYDRA_FLEET_STATE_HEADS_H
#define HYDRA_FLEET_STATE_HEADS_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* The heads of the project of the working directory, read from state v2 as
 * lib/state.sh and lib/state_v2.sh do. */
struct f_head { char project[64], id[64], directory[F_PATH]; };
/* The project of the working directory; false outside an initialised one. */
HYDRA_MUST_USE bool f_project_id(char id[64]);
/* The first record, in name order, that carries the branch, stopped or not. */
HYDRA_MUST_USE bool f_head_of_branch(const char *branch, struct f_head *head);
/* The branch of the active head with this tmux session, to free, or NULL. */
char *f_branch_of_session(const char *session);
/* A one-line field of the head's record, to free; "" when it has none. */
char *f_head_field(const struct f_head *head, const char *name);
/* The branch of the head whose tmux session this process runs in, to free. */
char *f_own_branch(void);
#endif
