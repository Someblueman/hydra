#ifndef HYDRA_PLAN_STATUS_H
#define HYDRA_PLAN_STATUS_H
#include "fleet/fleet.h"

/* plan status [RUN]: the state of a plan run, the latest one by default, what
 * it asks the user and what to do next. */
int plan_status_command(int argc, char **argv);
/* What the reviewer wrote, for a gate about a review: a title and at most 60
 * lines, to free. "" for another gate. */
char *plan_findings(const char *run, const char *gate);
#endif
