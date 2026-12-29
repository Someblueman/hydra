#ifndef HYDRA_FLEET_STATE_HEADS_H
#define HYDRA_FLEET_STATE_HEADS_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* The heads of the project of the working directory, read from state v2. */
struct f_head { char project[64], id[64], directory[F_PATH]; };
/* Every record of the project, stopped heads too, in name order. */
struct f_heads { char project[64]; struct f_head_row { struct f_head head; char *branch; } *rows; size_t count; };
/* False outside an initialised project; free with f_heads_free either way. */
HYDRA_MUST_USE bool f_heads_load(struct f_heads *heads);
void f_heads_free(struct f_heads *heads);
/* The first record that carries the branch, or NULL. */
const struct f_head *f_heads_find(const struct f_heads *heads, const char *branch);
/* Whether hydra list shows the record: an active head with a branch and a
 * session. */
bool f_head_listed(const struct f_head_row *row);
/* The project of the working directory; false outside an initialised one. */
HYDRA_MUST_USE bool f_project_id(char id[64]);
/* The same with the directory of its records, which has to exist. */
HYDRA_MUST_USE bool f_project_directory(char directory[F_PATH], char project[64]);
/* The first record, in name order, that carries the branch, stopped or not. */
HYDRA_MUST_USE bool f_head_of_branch(const char *branch, struct f_head *head);
/* The branch of the active head with this tmux session, to free, or NULL. */
char *f_branch_of_session(const char *session);
/* A one-line field of the head's record, to free; "" when it has none. */
char *f_head_field(const struct f_head *head, const char *name);
/* Saves a field of a branch's head under the lock of the project's state. */
HYDRA_MUST_USE bool f_head_put(const char *branch, const char *name, const char *value);
/* The same for a head that was found already. */
HYDRA_MUST_USE bool f_head_set(const struct f_head *head, const char *branch, const char *name, const char *value);
/* The first line of what a command prints, to free; NULL when it failed. */
char *f_answer_line(char *const argv[]);
/* The same for one path, which may hold line breaks. */
char *f_answer_path(char *const argv[]);
/* Whether id is kind ("head_", "instance_") and hexadecimal digits. */
bool f_valid_id(const char *id, const char *kind);
/* The branch of the head whose tmux session this process runs in, to free. */
char *f_own_branch(void);
#endif
