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
/* The target that means exactly this session for every tmux command: a bare
 * name is also taken as the start of another one's. False when it is too long. */
#define F_TMUX_TARGET 512
HYDRA_MUST_USE bool f_session_target(const char *name, char target[F_TMUX_TARGET]);
/* Asks tmux now whether the session is there, for a command that will change
 * it; not one of another project's head. A tmux that does not answer counts as
 * a session that is there. */
bool f_session_there(const char *name, const char *project);
#endif
