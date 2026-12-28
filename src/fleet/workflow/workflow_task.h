#ifndef HYDRA_WORKFLOW_TASK_H
#define HYDRA_WORKFLOW_TASK_H
#include "fleet/support/json.h"
#include "fleet/fleet.h"
#include "hydra_text.h"
/* Arguments are borrowed; returned JSON is owned by the caller. */
json_object *wt_cli(int argc, char **argv);
struct wt_transfer { int64_t calls, requests, responses; bool complete; };
json_object *wt_metric_record(const char *directory, const char *name, size_t limit);
/* A decimal state value of at most maximum. */
bool wt_scalar_number(const char *directory, const char *name, uint64_t maximum, uint64_t *value);
/* The directory of step id, or of its attempt's remote records, walked
 * without links through directories of this user alone. */
bool wt_step_path(const char *run, const char *id, char step[F_PATH]);
bool wt_attempt_remote(const char *step, unsigned number, char path[F_PATH]);
/* A remote observation, well formed and of the task the receipt names. */
bool wt_observation_verified(json_object *observation, json_object *receipt);
bool wt_nonnegative(json_object *object, const char *key, int64_t *out);
bool wt_transfer_read(const char *directory, struct wt_transfer *transfer);
int wt_metrics_tsv(const char *run);
/* The sums of the three metrics; -1 where the records do not establish one. */
struct wt_known { int64_t unknown_outcomes, operator_actions, transfer_bytes; };
struct wt_known wt_metrics_known(const char *run);
/* Statistics schema 5 remote rows: one per dispatched task step. */
void wt_remote_rows(const char *run, struct hydra_text *out);
int wt_remote_tsv(const char *run);
/* Adds the SHA-256 of run/file to record under the file name. */
int wt_digest_field(json_object *record, const char *run, const char *file);
json_object *wt_destination(const char *alias);
json_object *wt_bindings(const char *run);
json_object *wt_step_binding(const char *run, json_object *data, const char *id, const char *descriptor);
json_object *wt_source_binding(const char *run, json_object *bindings, json_object *binding);
bool wt_parent_receipt(const char *run, const char *step, const char *attempt, json_object *binding, json_object *receipt);
/* Makes this process the one coordinator of the run for as long as it lives. */
int wt_own(const char *run);
int wt_initialize(const char *run, const char *source);
json_object *wt_execute(const char *run, const char *step, const char *attempt);
json_object *wt_request(json_object *destination, json_object *request, unsigned seconds,
                        const char *metrics_dir);
#endif
