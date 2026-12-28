#define _XOPEN_SOURCE 700
#include "fleet/workflow/workflow_task.h"
#include "fleet/workflow/workflow_data.h"
#include "fleet/workflow/workflow_usage.h"
#include "fleet/agent/agent.h"
#include "fleet/placement/placement.h"
#include "fleet/support/files.h"
#include "fleet/task/task.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Remote evidence of a workflow run's task steps for statistics schema 5:
 * one `remote` row per task step whose latest attempt was dispatched, read
 * only from the records the fleet protocol wrote (dispatch binding, receipt
 * and observation, telemetry block 1 in the receipt runtime, transport
 * metrics, placement record), and one `usage` row when the collected result
 * carries the remote exec receipt. Every value is "-" unless the record
 * supplies it; a missing or unverifiable record never establishes a zero. */
#define COHORT_FIELD 79U
#define COHORT_ATTEMPTS 4096U

static void number(struct hydra_text *out, bool known, int64_t value) {
    if (known && value >= 0) hydra_text_format(out, "\t%lld", (long long)value); else hydra_text_add(out, "\t-");
}
/* The reason column names why telemetry fields are unknown: no block, or the
 * owner's own reason per field, joined and bounded. */
static void reasons(json_object *telemetry, char out[COHORT_FIELD + 1]) {
    json_object *unmeasured = f_field(telemetry, "unmeasured"); size_t used = 0;
    out[0] = '\0';
    if (!telemetry) { snprintf(out, COHORT_FIELD + 1, "no_telemetry_block"); return; }
    if (!json_object_is_type(unmeasured, json_type_object)) return;
    json_object_object_foreach(unmeasured, key, value) {
        const char *why = f_text(value); int n;
        if (!why) continue;
        n = snprintf(out + used, COHORT_FIELD + 1 - used, "%s%s=%s", used ? "," : "", key, why);
        if (n < 0 || (size_t)n >= COHORT_FIELD + 1 - used) { out[used] = '\0'; break; }
        used += (size_t)n;
    }
}
static void placement(json_object *observation, bool valid, const char *host, char mode[8], int64_t *generation, bool *generation_known) {
    json_object *record = NULL;
    const char *recorded;
    /* Only a readable record says more than the binding does. */
    if (valid && placement_record_load(f_string(observation, "task_id"), &record) != F_FOUND) record = NULL;
    recorded = f_string(record, "mode");
    /* A workflow binding pins its destination; only a placement record can say auto. */
    snprintf(mode, 8, "%s", recorded && !strcmp(recorded, "auto") ? "auto" : "pinned");
    *generation_known = valid && wt_nonnegative(observation, "assignment_generation", generation) && *generation > 0;
    if (!*generation_known && record && wt_nonnegative(record, "generation", generation) && *generation > 0) *generation_known = true;
    if (!*generation_known && record && recorded && host && !strcmp(recorded, host)) { *generation = 1; *generation_known = true; }
    json_object_put(record);
}
/* The remote exec receipt (agent.json) collected with the result. */
static void usage_row(struct hydra_text *out, const char *remote, const char *step) {
    json_object *envelope = wt_metric_record(remote, "result.json", TASK_PACKAGE_LIMIT + 1024), *files = f_field(f_field(envelope, "result"), "evidence");
    json_object *agent = NULL, *usage; size_t i; char *decoded = NULL;
    for (i = 0; !agent && json_object_is_type(files, json_type_array) && i < json_object_array_length(files); i++) {
        json_object *file = json_object_array_get_idx(files, i); const char *path = f_string(file, "path"), *hex = f_string(file, "hex"); int64_t bytes;
        if (!path || strncmp(path, "exec/", 5) || strlen(path) < 11 || strcmp(path + strlen(path) - 11, "/agent.json") ||
            !hex || !wt_nonnegative(file, "bytes", &bytes) || bytes > (int64_t)TASK_FILE_LIMIT || strlen(hex) != (size_t)bytes * 2 ||
            !(decoded = malloc((size_t)bytes + 1))) continue;
        if (!f_hex_decode(hex, (size_t)bytes, decoded)) agent = f_parse(decoded);
        free(decoded); decoded = NULL;
    }
    if (agent) {
        usage = f_field(agent, "usage");
        hydra_text_add(out, "usage"); wu_text(out, step); wu_text(out, f_string(agent, "profile")); wu_text(out, f_string(f_field(agent, "probe"), "executable_version"));
        wu_text(out, agent_receipt_setting(agent, "model")); wu_text(out, agent_receipt_setting(agent, "reasoning_effort"));
        wu_count(out, usage, "input_tokens"); wu_count(out, usage, "cached_input_tokens"); wu_count(out, usage, "output_tokens");
        wu_cost(out, usage);
        hydra_text_add(out, "\n");
    }
    json_object_put(agent); json_object_put(envelope);
}
static void processor(struct hydra_text *out, json_object *telemetry) {
    int64_t user = 0, sys = 0;
    bool known = wt_nonnegative(telemetry, "cpu_user_microseconds", &user) && wt_nonnegative(telemetry, "cpu_system_microseconds", &sys) && user <= INT64_MAX - sys;
    number(out, known, known ? user + sys : 0);
}
static void remote_row(struct hydra_text *out, const char *remote, const char *step, json_object *destination) {
    json_object *observation = wt_metric_record(remote, "observation.json", 131072), *receipt = wt_metric_record(remote, "receipt.json", 131072);
    json_object *runtime = f_field(observation, "runtime"), *telemetry = f_field(runtime, "telemetry");
    const char *kind = f_string(destination, "kind"), *alias = f_string(destination, "alias");
    bool valid = wt_observation_verified(observation, receipt), generation_known, wall_known, rss_known; int64_t generation = 0, wall = 0, rss = 0; char mode[8], why[COHORT_FIELD + 1];
    struct wt_transfer transfer = {0};
    const char *host = kind && !strcmp(kind, "local") ? "local" : alias;
    if (telemetry && !f_number_is(telemetry, "schema_version", 1)) telemetry = NULL;
    if (!valid) telemetry = NULL;
    placement(observation, valid, host, mode, &generation, &generation_known);
    hydra_text_add(out, "remote"); wu_text(out, step); wu_text(out, host); wu_text(out, kind); wu_text(out, mode); number(out, generation_known, generation);
    wu_text(out, valid ? f_string(runtime, "state") : NULL);
    wall_known = wt_nonnegative(telemetry, "wall_seconds", &wall);
    rss_known = wt_nonnegative(telemetry, "peak_rss_bytes", &rss);
    number(out, wall_known, wall); processor(out, telemetry); number(out, rss_known, rss);
    if (wt_transfer_read(remote, &transfer) && transfer.complete && transfer.requests <= INT64_MAX - transfer.responses) {
        number(out, true, transfer.calls); number(out, true, transfer.requests + transfer.responses);
    } else { hydra_text_add(out, "\t-\t-"); }
    if (valid) reasons(telemetry, why); else snprintf(why, sizeof(why), "receipt_unverified");
    wu_text(out, why);
    hydra_text_add(out, "\n");
    if (valid) usage_row(out, remote, step);
    json_object_put(receipt); json_object_put(observation);
}
static void step_row(struct hydra_text *out, const char *run, const char *id, json_object *binding) {
    char step[F_PATH], remote[F_PATH]; uint64_t attempts;
    if (!wt_step_path(run, id, step) || !wt_scalar_number(step, "attempts", COHORT_ATTEMPTS, &attempts) || !attempts ||
        !wt_attempt_remote(step, (unsigned)attempts, remote)) return;
    remote_row(out, remote, id, f_field(binding, "destination"));
}
void wt_remote_rows(const char *run, struct hydra_text *out) {
    json_object *bindings = wt_metric_record(run, "tasks.json", F_LIMIT), *steps = f_field(bindings, "steps");
    if (f_number_is(bindings, "schema_version", 1) && json_object_is_type(steps, json_type_object) &&
        (unsigned)json_object_object_length(steps) <= WD_STEPS) {
        json_object_object_foreach(steps, id, binding) step_row(out, run, id, binding);
    }
    json_object_put(bindings);
}
int wt_remote_tsv(const char *run) {
    struct hydra_text rows = {0};
    wt_remote_rows(run, &rows);
    return wu_print(&rows);
}
