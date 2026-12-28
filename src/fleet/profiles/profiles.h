#ifndef HYDRA_FLEET_PROFILES_PROFILES_H
#define HYDRA_FLEET_PROFILES_PROFILES_H
#include "fleet/fleet.h"
#include "fleet/support/caller.h"
#include "hydra_text.h"

/* hydra agent: which agents there are, where they are on this computer and
 * which one is used when none is named. */
int agent_command(int argc, char **argv);
/* hydra capabilities --json: the same for programs. */
int capabilities_command(int argc, char **argv);

/* --- default.c --- */

/* The two defaults, as files of HYDRA_HOME/agents and settings of a project. */
#define DEFAULT_HEADS "default-profile"
#define DEFAULT_STEPS "default-step-profile"
/* The one for every project, to free; "" when there is none. */
char *default_everywhere(const char *key);
/* Whether a plan can name the agent and run its steps with it. */
HYDRA_MUST_USE bool default_does_steps(const char *name);
/* hydra agent default [<name>|off] [--steps] [--project] */
HYDRA_MUST_USE bool agent_default(struct f_caller *by, int argc, char **argv);

/* --- locate.c --- */

/* hydra agent locate [--record EXECUTABLE PATH | --forget EXECUTABLE] */
HYDRA_MUST_USE bool agent_locate(struct f_caller *by, int argc, char **argv);
#endif
