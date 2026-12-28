#ifndef HYDRA_PLAN_STATUS_H
#define HYDRA_PLAN_STATUS_H
#include "fleet/fleet.h"

/* plan status [RUN]: the state of a plan run, the latest one by default, what
 * it asks the user and what to do next. */
int plan_status_command(int argc, char **argv);
/* The directory of a plan run, the latest one for ""; says why there is none. */
bool plan_run_find(char directory[F_PATH], const char *wanted);
/* Whether the step waits for an answer; request is what it asks then. */
bool plan_step_asks(const char *run, const char *step, char request[F_PATH]);
/* Whether the plan asks something on another computer. */
bool plan_asks_away(const char *run);
/* What the reviewer wrote, for a gate about a review: a title and at most 60
 * lines, to free. "" for another gate. */
char *plan_findings(const char *run, const char *gate);
#endif
