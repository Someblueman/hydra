#ifndef HYDRA_FLEET_HEAD_HELPER_H
#define HYDRA_FLEET_HEAD_HELPER_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* Another program of Hydra, such as hydra-core: the one that the environment
 * variable names, else the one built or installed beside hydra. */
HYDRA_MUST_USE bool helper_find(const char *program, const char *variable, char path[F_PATH]);
/* Says what is wrong with the words of a command and then how it is used, which
 * is still the shell's to say. Always false. */
bool usage_refused(const char *command, const char *format, ...) HYDRA_PRINTF(2, 3);
/* Runs a program in the user's terminal and waits; its exit status. */
int helper_run(char *const argv[]);
/* The same for a program that the user chooses with: it reads input, and what
 * it prints goes to answer, to free. */
int helper_choose(char *const argv[], const char *input, char **answer);
#endif
