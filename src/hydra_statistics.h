#ifndef HYDRA_STATISTICS_H
#define HYDRA_STATISTICS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HS_RUNS 128
#define HS_STEPS 1024
#define HS_SESSIONS 256
enum hs_state { HS_SUCCEEDED, HS_FAILED, HS_RUNNING, HS_QUEUED, HS_BLOCKED, HS_CANCELLED, HS_UNKNOWN, HS_STATES };
struct hs_run {
    char id[80], name[80], project[80], state[40];
    uint64_t created, started, completed, verified;
    unsigned recoveries;
    bool recoveries_known, planned;
    uint64_t unknown_outcomes, interventions, transfer_bytes;
    bool unknown_outcomes_known, interventions_known, transfer_bytes_known;
    bool partial;
};
/* Agent evidence recorded by a step's exec receipt (schema 4 U rows). Each
 * count has its own known flag: an unreported count is unknown, never zero. */
enum hs_usage_count { HS_TOKENS_IN, HS_TOKENS_CACHED, HS_TOKENS_OUT, HS_COST_MICROUSD, HS_USAGE_COUNTS };
struct hs_usage {
    char profile[80], version[80], model[80], effort[80]; /* the writer cuts at 79 */
    uint64_t counts[HS_USAGE_COUNTS];
    bool known[HS_USAGE_COUNTS];
    bool recorded;
};
/* Remote execution evidence of a step's latest attempt (schema 5 T rows):
 * the dispatch binding and placement record name host, transport, placement
 * mode and assignment generation; the receipt runtime's telemetry block 1
 * carries owner-measured wall, CPU and peak RSS; transport metrics carry
 * calls and bytes. Each count has its own known flag and reason names why
 * telemetry is absent: unmeasured is unknown, never zero. */
enum hs_remote_count { HS_WALL_SECONDS, HS_CPU_MICROSECONDS, HS_PEAK_RSS_BYTES, HS_TRANSPORT_CALLS, HS_TRANSPORT_BYTES, HS_REMOTE_COUNTS };
struct hs_remote {
    bool recorded, generation_known;
    char host[80], transport[12], placement[8], state[24], reason[80];
    unsigned generation;
    uint64_t counts[HS_REMOTE_COUNTS];
    bool known[HS_REMOTE_COUNTS];
};
struct hs_step {
    size_t run;
    char id[65], kind[32], state[40];
    uint64_t started, completed, ready, first_started;
    unsigned attempts;
    bool attempts_known;
    struct hs_usage usage;
    struct hs_remote remote;
};
/* One head session (schema 6 H rows): an instance of a head from its start to
 * its teardown, or to the resume that superseded it. Every time has its own
 * known flag: an unknown time is never zero. Active and quiet seconds are
 * inferred from terminal output while an observer watched, except for the
 * reported seconds, which an adapter stated; the rest of the session is
 * unobserved. */
enum hs_session_token { HS_SESSION_IN, HS_SESSION_CACHED, HS_SESSION_OUT, HS_SESSION_TOKENS };
#define HS_TOKEN_DAYS 14
enum hs_session_state { HS_SESSION_OPEN, HS_SESSION_ENDED, HS_SESSION_SUPERSEDED };
struct hs_session {
    char head[80], instance[80], branch[128], profile[40], outcome[16];
    enum hs_session_state state;
    bool headless;
    uint64_t started, ended, active, quiet, unobserved, reported;
    bool started_known, ended_known, active_known, quiet_known, unobserved_known, reported_known;
    /* What the agent wrote down itself (schema 7 K rows); input includes the
     * cached part. tokens_daily is input and output of the last 14 times 24
     * hours before the sample, today last. */
    bool tokens_known;
    uint64_t tokens[HS_SESSION_TOKENS], tokens_daily[HS_TOKEN_DAYS];
};
/* Caller owns this bounded value object and its storage. Loading replaces it.
 * Missing numeric evidence stays unknown; malformed framing rejects the stream. */
struct hs_model {
    struct hs_run runs[HS_RUNS];
    struct hs_step steps[HS_STEPS];
    struct hs_session sessions[HS_SESSIONS];
    size_t run_count, step_count, session_count, warnings;
    uint64_t observed;
    unsigned schema_version;
    char warning[256];
};
/* location: "" (all), "local", "remote", or one host alias; a run is remote
 * when any of its recorded steps ran as a remote task. */
struct hs_filter { unsigned days; bool attention; char query[80], workflow[80], location[80]; };
struct hs_summary {
    size_t runs, steps, run_states[HS_STATES], step_states[HS_STATES];
    size_t attempts_known, duration_known, undated, excluded_undated, partial_runs;
    uint64_t attempts, retries, duration_sum, duration_max;
    size_t daily[7];
    /* Agent steps with a receipt, and per count how many reported it. */
    size_t agent_steps, usage_known[HS_USAGE_COUNTS];
    uint64_t usage[HS_USAGE_COUNTS];
    /* Remote task steps, those whose receipt carries a telemetry block, and
     * per count how many reported it. Sums, except peak RSS which is the
     * maximum over the steps that reported it. */
    size_t remote_steps, remote_telemetry, remote_known[HS_REMOTE_COUNTS];
    uint64_t remote[HS_REMOTE_COUNTS];
};
bool hs_run_remote(const struct hs_model *m, size_t run, const char *host);
bool hs_remote_telemetry(const struct hs_remote *r);
void hs_remote_add(struct hs_summary *out, const struct hs_step *step);
/* Cohorts over the matched runs' steps: by location, host, placement mode,
 * assignment generation and agent provider. Measurements follow the same
 * known/unknown rule; `unmeasured` counts steps without telemetry and
 * `reason` names the first recorded reason. */
enum hs_cohort_kind { HS_BY_LOCATION, HS_BY_HOST, HS_BY_PLACEMENT, HS_BY_GENERATION, HS_BY_PROVIDER, HS_COHORT_KINDS };
#define HS_COHORTS 32
struct hs_cohort {
    char key[80], reason[80];
    size_t runs, steps, step_states[HS_STATES], duration_known, unmeasured;
    uint64_t duration_sum;
    struct hs_summary totals;    /* its usage and remote measurements only */
};
const char *hs_cohort_kind_name(enum hs_cohort_kind kind);
size_t hs_cohorts(const struct hs_model *m, const struct hs_filter *filter, enum hs_cohort_kind kind,
                  struct hs_cohort *out, size_t capacity);
bool hs_load(FILE *input, struct hs_model *out);
enum hs_state hs_state(const char *state);
bool hs_matches(const struct hs_model *m, size_t run, const struct hs_filter *filter);
/* Summary includes exactly the matched run cohort and all its recorded steps.
 * Durations are completed latest attempts, not total run/verification duration. */
void hs_summarize(const struct hs_model *m, const struct hs_filter *filter, struct hs_summary *out);
bool hs_duration(const struct hs_model *m, const struct hs_step *step, uint64_t *seconds);
/* Adds one step's recorded usage to a summary; used for run and scope totals. */
void hs_usage_add(struct hs_summary *out, const struct hs_step *step);
/* Head sessions match the days, attention and query filters; a workflow
 * filter does not apply to them. Attention means a failed or blocked outcome.
 * Sessions are local work: a remote or host location filter matches none. */
bool hs_session_matches(const struct hs_model *m, size_t session, const struct hs_filter *filter);
/* From the start to the end, or to the sample time while the session is open. */
bool hs_session_length(const struct hs_model *m, const struct hs_session *s, uint64_t *seconds);
/* Sums over the matched sessions, each with the number of sessions that
 * contributed: sessions is the eligible count for all of them. Observed time
 * is active plus quiet; coverage is observed over observed plus unobserved. */
struct hs_session_summary {
    size_t sessions, open, undated, excluded_undated;
    size_t length_known, activity_known, coverage_known;
    uint64_t length_sum, length_max, active_sum, quiet_sum, unobserved_sum, reported_sum;
    size_t daily[7];
    size_t tokens_known;
    uint64_t tokens[HS_SESSION_TOKENS], tokens_daily[HS_TOKEN_DAYS];
};
void hs_session_summarize(const struct hs_model *m, const struct hs_filter *filter, struct hs_session_summary *out);
enum hs_metric { HS_QUEUE, HS_ELAPSED, HS_VERIFIED, HS_RECOVERIES, HS_METRICS };
enum hs_evidence { HS_INELIGIBLE, HS_MISSING, HS_KNOWN };
struct hs_metric_summary {
    size_t eligible, known, daily_known[7];
    uint64_t sum, maximum, p50, p95, daily_sum[7];
};
/* Index addresses steps for queue delay, runs otherwise. Outputs are caller-owned. */
enum hs_evidence hs_sample(const struct hs_model *m, enum hs_metric metric, size_t index, uint64_t *value);
void hs_metric_summarize(const struct hs_model *m, const struct hs_filter *filter,
                         enum hs_metric metric, struct hs_metric_summary *out);
/* Stable machine projection over the validated, bounded model. */
bool hs_write_metrics_json(FILE *out, const struct hs_model *m,
                           const struct hs_filter *filter);
/* 1 to 79 lower-case letters, digits, '_' and '-'. */
bool hs_id(const char *s);
/* Seconds since the epoch of a time such as 2026-11-14T08:00:00Z; 0 when it
 * is not one. */
uint64_t hs_iso_time(const char *s);
const char *hs_coverage(size_t eligible, size_t known); /* unavailable, unknown, partial or known */
void hs_write_cohorts_json(FILE *out, const struct hs_model *m, const struct hs_filter *filter);
void hs_write_telemetry_json(FILE *out, const struct hs_summary *summary);
void hs_write_remote_json(FILE *out, const struct hs_summary *summary);
bool hs_write_metrics_compare_json(FILE *out, const struct hs_model *left,
                                   const struct hs_model *right,
                                   const struct hs_filter *filter);
bool hs_write_metrics_compare_text(FILE *out, const struct hs_model *left,
                                   const struct hs_model *right,
                                   const struct hs_filter *filter);
int hs_statistics_cli_json(const char *path, FILE *out, FILE *err);
int hs_statistics_cli_compare(const char *left_path, const char *right_path,
                              bool plain, FILE *out, FILE *err);
#endif
