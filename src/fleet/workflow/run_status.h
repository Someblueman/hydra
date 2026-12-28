#ifndef HYDRA_FLEET_RUN_STATUS_H
#define HYDRA_FLEET_RUN_STATUS_H
#include "fleet/fleet.h"

/* workflow status RUN [--json]: the recorded state of a run and its steps. */
int run_status_command(int argc, char **argv);
/* The same as text for a caller that found the run itself. False when the
 * steps could not be read. */
bool run_status_print_text(const char *directory, const char *run);
/* Whether the process that last drove the run still is there. */
bool run_owner_active(const char *directory);
/* The same, and it reported a moment ago. */
bool run_owner_fresh(const char *directory);
/* The directory of the project's runs, or false after saying why not. */
bool run_status_runs(char directory[F_PATH], const char *command, bool json);
#endif
