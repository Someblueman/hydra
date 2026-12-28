#ifndef HYDRA_FLEET_REPORTS_REPORTS_H
#define HYDRA_FLEET_REPORTS_REPORTS_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "hydra_text.h"
#include <stdint.h>

/* What is reported about a head and kept with its current instance: the
 * outcome that somebody declared, the status that Hydra or an adapter saw, and
 * whether its terminal is active or quiet. */
struct report_head { struct f_head head; char branch[512], instance[64], directory[F_PATH]; };
/* Finds the head and its current instance; says when there is none. */
HYDRA_MUST_USE bool report_head_load(struct report_head *found, const char *branch);

/* REPORT_BUSY: another command keeps the project's state. */
enum report_result { REPORT_DONE, REPORT_BUSY, REPORT_FAILED };
/* instance: "" or the only one the report is about. exit_code: "" or a number. */
struct report_status { const char *branch, *status, *source, *confidence, *exit_code, *instance; };
HYDRA_MUST_USE enum report_result report_observed(const struct report_status *report);
struct report_outcome { const char *branch, *outcome, *actor_kind, *actor, *summary, *instance; };
HYDRA_MUST_USE enum report_result report_declared(const struct report_outcome *report);

/* An observer (the control centre) infers from what a terminal prints whether
 * its head is active or quiet, and records each change in the instance's
 * activity log. Neither says what the agent waits for. */
struct report_activity { const char *branch, *instance, *state; int64_t since; };
/* *changed is false when that state is the one recorded last. */
HYDRA_MUST_USE bool report_activity(const struct report_activity *report, bool *changed);

/* While an observer watches a project it keeps activity/coverage current, so
 * that time nobody watched can be told from quiet time. One that has not
 * reported for COVERAGE_STALE seconds has stopped. Dropping old intervals makes
 * the time before them unknown, which the first line says. */
#define COVERAGE_STALE 45
#define COVERAGE_INTERVALS 512U
struct coverage_interval { int64_t first, last; };
struct coverage { int64_t unknown_before; struct coverage_interval *intervals; size_t count; };
/* Reads the file's text, which it changes. False for a damaged one; the caller
 * frees intervals either way. There is room for one interval more. */
HYDRA_MUST_USE bool coverage_parse(struct coverage *coverage, char *text);
HYDRA_MUST_USE bool coverage_beat(const char *project, int64_t now, size_t most);

/* hydra outcome and hydra adapter <ingest|activity|watch>. */
int outcome_command(int argc, char **argv);
int adapter_command(int argc, char **argv);
#endif
