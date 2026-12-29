#ifndef HYDRA_FLEET_SUPPORT_TMUX_H
#define HYDRA_FLEET_SUPPORT_TMUX_H
#include "fleet/support/process.h"
#include "hydra_tmux.h"

/* Running the calls of hydra_tmux.h and waiting for the answer. */

/* As f_run. */
int f_tmux(struct tmux_call call, const char *input, unsigned seconds, struct f_capture *cap);
/* Says nothing; whether it succeeded. */
bool terminal_do(struct tmux_call call);
/* The same, and what tmux complains about goes to complaint, to free. */
bool terminal_try(struct tmux_call call, char **complaint);
/* The first line it prints, to free, or NULL. */
char *terminal_ask(struct tmux_call call);
/* All it prints. */
char *terminal_text(struct tmux_call call);
#endif
