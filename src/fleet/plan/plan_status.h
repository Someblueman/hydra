#ifndef HYDRA_PLAN_STATUS_H
#define HYDRA_PLAN_STATUS_H
#include "fleet/fleet.h"
#include <json-c/json.h>

/* plan status [RUN]: the state of a plan run, the latest one by default, what
 * it asks the user and what to do next. */
int plan_status_command(int argc, char **argv);
/* findings <run> <gate>: what the reviewer wrote, for a gate about a review. */
json_object *plan_findings_cli(int argc, char **argv);
#endif
