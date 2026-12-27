#ifndef HYDRA_FLEET_STATE_SESSIONS_H
#define HYDRA_FLEET_STATE_SESSIONS_H
#include "hydra_text.h"

/* The tmux sessions of this moment, asked for once. A session that belongs to
 * a head of another project is left out: its name says nothing here. */
struct f_sessions { char *names; char *current; };
/* Empty without tmux or without a server; free with f_sessions_free. */
void f_sessions_load(struct f_sessions *sessions, const char *project);
void f_sessions_free(struct f_sessions *sessions);
bool f_sessions_has(const struct f_sessions *sessions, const char *name);
#endif
