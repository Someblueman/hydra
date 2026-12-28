#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/transport/remote.h"
#include "fleet/transport/standing.h"
#include "fleet/support/parallel.h"
#include "fleet/support/process.h"
#include "fleet/support/shape.h"
#include "fleet/fleet.h"
#include "fleet/revocation/revocation.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OBSERVATION_CACHE_LIMIT (2U * 1024U * 1024U)
#define OBSERVATION_TASK_LIMIT 512U
#define OBSERVATION_STEP_LIMIT 512U
#define OBSERVATION_REQUEST_LIMIT 32U

static int host_order(const void *left, const void *right) {
    const char *a = f_string(*(json_object *const *)left, "host"), *b = f_string(*(json_object *const *)right, "host");
    return strcmp(a ? a : "", b ? b : "");
}
/* One question to every host at once: row makes a host's row in a process of
 * its own, and collect takes it here (NULL when there is none). */
struct aggregate {
    json_object *names, *hosts, *listed;
    json_object *(*row)(const struct aggregate *, const char *);
    void (*collect)(struct aggregate *, const char *, json_object *);
    const char *action;
    size_t limit;
    int64_t now;
    unsigned seconds, jobs;
    bool failed, succeeded;
    /* The control centre: due gets the hosts to ask again without waiting. */
    bool ask_now; json_object *due;
};
static const char *host_name(const struct aggregate *a, size_t host) {
    return f_text(json_object_array_get_idx(a->names, host));
}
static json_object *aggregate_row(void *context, size_t host) {
    const struct aggregate *a = context;
    return a->row(a, host_name(a, host));
}
/* False, with nothing left to free, when there are too many hosts or workers.
 * After a stop request only the hosts that had answered are collected. */
static bool aggregate_run(struct aggregate *a) {
    json_object *rows; size_t i, count;
    a->names = f_remotes(); count = json_object_array_length(a->names);
    if (count > F_PARALLEL || !a->jobs || a->jobs > F_PARALLEL) { json_object_put(a->names); return false; }
    a->hosts = json_object_new_array();
    rows = f_parallel(count, a->jobs, a->limit, aggregate_row, a);
    for (i = 0; i < count; i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        if (row || !f_stopped) a->collect(a, host_name(a, i), json_object_get(row));
    }
    json_object_put(rows); json_object_put(a->names);
    json_object_array_sort(a->hosts, host_order);
    return true;
}
static json_object *action_row(const struct aggregate *a, const char *name) {
    struct f_remote remote; json_object *row;
    row = revocation_blocked("transport", name) ? revocation_error("fleet", "transport", name) :
        f_remote_load(name, &remote) ? f_error("fleet", "invalid_alias", name) : f_observe(&remote, a->action, a->seconds);
    f_string_add(row, "host", name);
    return row;
}
static void action_collect(struct aggregate *a, const char *name, json_object *row) {
    (void)name;
    if (!row) row = f_error("fleet", "worker_failed", "host worker did not return a result");
    if (json_object_get_boolean(f_field(row, "ok"))) a->succeeded = true; else a->failed = true;
    json_object_array_add(a->hosts, row);
}
json_object *f_aggregate(const char *action, unsigned seconds, unsigned jobs) {
    struct aggregate a = {.action = action, .seconds = seconds, .jobs = jobs, .limit = F_LIMIT, .row = action_row, .collect = action_collect};
    json_object *data, *result;
    if (!aggregate_run(&a)) return f_error("fleet", "limit", "fleet supports at most 16 hosts");
    data = json_object_new_object();
    json_object_object_add(data, "hosts", a.hosts);
    json_object_object_add(data, "partial", json_object_new_boolean(a.failed && a.succeeded));
    result = (a.failed || f_stopped) ? f_error("fleet", f_stopped ? "cancelled" : "partial_failure", "some hosts could not be observed") : f_success("fleet", NULL);
    json_object_object_add(result, "data", data); return result;
}

static bool small_configuration(json_object *value) {
    return strlen(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN)) < 131072;
}
#define TEXT(name, bytes) {.key = name, .kind = F_TEXT, .most = (bytes) - 1}
#define TEXT_OR_NULL(name, bytes) {.key = name, .kind = F_TEXT, .may_lack = true, .most = (bytes) - 1}
#define TIME_OR_NULL(name) {.key = name, .kind = F_NUMBER, .may_lack = true, .most = INT64_MAX}
#define RECORD(name, shape) {.key = name, .kind = F_RECORD, .of = shape}
static const char *const waiting_reasons[] = {"admission", "dependency", "authentication", "approval", "reconciliation", "none", NULL};
static const struct f_shape owner_shape = {.members = (const struct f_member[]){
    TEXT("kind", 64), TEXT("state", 64), TEXT_OR_NULL("recorded_state", 64), TEXT_OR_NULL("failure", 1024), {.key = NULL}}};
static const struct f_shape waiting_shape = {.members = (const struct f_member[]){
    {.key = "reason", .kind = F_TEXT, .words = waiting_reasons}, TEXT("detail", 1024), TEXT("next_action", 1024), {.key = NULL}}};
static const struct f_shape times_shape = {.members = (const struct f_member[]){
    TIME_OR_NULL("accepted_at"), TIME_OR_NULL("started_at"), TIME_OR_NULL("resumed_at"), TIME_OR_NULL("finished_at"),
    TIME_OR_NULL("receiver_observed_at"), {.key = NULL}}};
static const struct f_shape contract_shape = {.members = (const struct f_member[]){
    TEXT("availability", 32), TEXT("reason", 1024),
    {.key = "missing_evidence", .kind = F_TEXTS, .most = OBSERVATION_REQUEST_LIMIT, .each = 1023}, {.key = NULL}}};
static const struct f_shape request_shape = {.members = (const struct f_member[]){
    TEXT("request_id", 128), TEXT("step_id", 128), TEXT("state", 64), TEXT_OR_NULL("message", 1024), TEXT_OR_NULL("expires_at", 128), {.key = NULL}}};
static const struct f_shape step_shape = {.members = (const struct f_member[]){
    TEXT("step_id", 128), TEXT_OR_NULL("attempt_id", 128), TEXT("state", 64), TEXT("agent_profile", 128), TEXT("kind", 64),
    TEXT("waiting_reason", 32), {.key = NULL}}};
static const struct f_shape task_shape = {.members = (const struct f_member[]){
    TEXT("task_id", 128), TEXT_OR_NULL("run_id", 128), TEXT_OR_NULL("step_id", 128), TEXT_OR_NULL("attempt_id", 128),
    TEXT("execution_state", 64), TEXT_OR_NULL("assigned_host", 256), TEXT_OR_NULL("workspace", F_PATH), TEXT("agent_profile", 128),
    RECORD("execution_owner", &owner_shape), RECORD("waiting", &waiting_shape), RECORD("observation_timestamps", &times_shape),
    RECORD("contract", &contract_shape),
    {.key = "effective_configuration", .kind = F_RECORD, .fits = small_configuration, .says = "is longer than 128 KiB"},
    {.key = "pending_requests", .kind = F_RECORDS, .most = OBSERVATION_REQUEST_LIMIT, .of = &request_shape},
    {.key = "steps", .kind = F_RECORDS, .most = OBSERVATION_STEP_LIMIT, .of = &step_shape}, {.key = NULL}}};
static const struct f_shape snapshot_shape = {.members = (const struct f_member[]){
    {.key = "snapshot_schema_version", .kind = F_NUMBER, .least = 1, .most = 1}, TIME_OR_NULL("receiver_observed_at"),
    {.key = "tasks", .kind = F_RECORDS, .most = OBSERVATION_TASK_LIMIT, .of = &task_shape}, {.key = NULL}}};
static const struct f_shape cache_shape = {.members = (const struct f_member[]){
    {.key = "schema_version", .kind = F_NUMBER, .least = 1, .most = 1}, {.key = "host", .kind = F_TEXT}, {.key = "target", .kind = F_TEXT},
    {.key = "home", .kind = F_TEXT}, {.key = "last_confirmed_at", .kind = F_NUMBER, .most = INT64_MAX},
    RECORD("snapshot", &snapshot_shape), {.key = NULL}}};
#undef TEXT
#undef TEXT_OR_NULL
#undef TIME_OR_NULL
#undef RECORD

bool f_observation_task_valid(json_object *task) { return f_shape_fits(task, &task_shape, NULL); }

static bool duplicate_task(json_object *tasks, size_t index, const char *task_id) {
    size_t i;
    for (i = 0; i < index; i++) if (!strcmp(f_string(json_object_array_get_idx(tasks, i), "task_id"), task_id)) return true;
    return false;
}

/* why gets the reason when it does not hold. */
static bool snapshot_holds(json_object *snapshot, struct hydra_text *why) {
    json_object *tasks = f_field(snapshot, "tasks"); size_t i;
    if (!f_shape_fits(snapshot, &snapshot_shape, why)) return false;
    for (i = 0; i < json_object_array_length(tasks); i++) {
        const char *id = f_string(json_object_array_get_idx(tasks, i), "task_id");
        if (duplicate_task(tasks, i, id)) { hydra_text_format(why, "tasks has %s twice", id); return false; }
    }
    return true;
}

static int cache_path(char path[F_PATH], const char *name) {
    char directory[F_PATH], filename[160];
    if (!f_name(name) || f_path(directory, sizeof(directory), f_home, "fleet/observations") ||
        snprintf(filename, sizeof(filename), "%s.json", name) >= (int)sizeof(filename) ||
        f_path(path, F_PATH, directory, filename)) return -1;
    return 0;
}

static json_object *cache_read(const struct f_remote *remote) {
    char path[F_PATH], directory[F_PATH]; json_object *cache; struct hydra_text why = {0}; bool usable;
    if (cache_path(path, remote->name) || f_path(directory, sizeof(directory), f_home, "fleet/observations") ||
        !f_private_entry(directory, true) || !f_private_entry(path, false)) return NULL;
    cache = f_read_json(path, OBSERVATION_CACHE_LIMIT);
    usable = f_shape_fits(cache, &cache_shape, NULL) && !strcmp(f_string(cache, "host"), remote->name) &&
        !strcmp(f_string(cache, "target"), remote->target) && !strcmp(f_string(cache, "home"), remote->home) &&
        snapshot_holds(f_field(cache, "snapshot"), &why);
    hydra_text_free(&why);
    if (usable) return cache;
    json_object_put(cache);
    return NULL;
}

static void cache_write(const struct f_remote *remote, json_object *snapshot, int64_t confirmed) {
    char directory[F_PATH], path[F_PATH]; json_object *cache; const char *text;
    if (cache_path(path, remote->name) || f_path(directory, sizeof(directory), f_home, "fleet/observations") ||
        f_mkdirs(directory) || !f_private_entry(directory, true) || confirmed < 0) return;
    cache = json_object_new_object(); json_object_object_add(cache, "schema_version", json_object_new_int(1));
    f_string_add(cache, "host", remote->name); f_string_add(cache, "target", remote->target); f_string_add(cache, "home", remote->home);
    json_object_object_add(cache, "last_confirmed_at", json_object_new_int64(confirmed)); json_object_object_add(cache, "snapshot", json_object_get(snapshot));
    text = json_object_to_json_string_ext(cache, JSON_C_TO_STRING_PLAIN); (void)f_write(path, text, strlen(text), true); json_object_put(cache);
}

static json_object *clone_json(json_object *object) {
    return object ? f_parse(json_object_to_json_string_ext(object, JSON_C_TO_STRING_PLAIN)) : NULL;
}

static const char *failure_state(const char *code) {
    if (!code) return "unavailable";
    if (!strcmp(code, "offline") || !strcmp(code, "timeout") || !strcmp(code, "cancelled") || !strcmp(code, "transport_failed")) return "unreachable";
    if (!strcmp(code, "authentication_failed")) return "authentication";
    if (!strcmp(code, "capability_unavailable") || !strcmp(code, "version_mismatch")) return "unsupported";
    if (!strcmp(code, "invalid_response")) return "malformed";
    return "remote_error";
}

static void connection(json_object *data, const char *state, const char *code) {
    json_object *value = json_object_new_object(); f_string_add(value, "state", state); f_nullable_add(value, "error", code); json_object_object_add(data, "connection", value);
}

static void freshness(json_object *data, int64_t confirmed, int64_t now, bool stale) {
    json_object *value = json_object_new_object(); int64_t age = -1;
    if (confirmed >= 0 && now >= confirmed && now - confirmed <= 31536000LL) age = now - confirmed;
    f_string_add(value, "state", age >= 0 ? (stale ? "stale" : "fresh") : "unknown"); f_nullable_int_add(value, "age_seconds", age);
    json_object_object_add(data, "freshness", value); f_nullable_int_add(data, "last_confirmed_at", confirmed);
}

/* Says which part of the answer is wrong; takes why. */
static json_object *malformed_row(const struct f_remote *remote, struct hydra_text *why) {
    struct hydra_text message = {0}; char *reason = hydra_text_take(why), *text; json_object *row;
    hydra_text_format(&message, "receiver returned a malformed observation snapshot: %s", reason ? reason : "out of memory");
    text = hydra_text_take(&message);
    row = f_error("fleet-overview", "invalid_response", text ? text : "receiver returned a malformed observation snapshot");
    f_string_add(row, "host", remote->name);
    free(reason); free(text);
    return row;
}
/* A recorded answer must not replace what somebody has learnt since. */
static bool newer_cached(const struct f_remote *remote, int64_t confirmed) {
    json_object *cache = cache_read(remote);
    bool newer = cache && json_object_get_int64(f_field(cache, "last_confirmed_at")) > confirmed;
    json_object_put(cache);
    return newer;
}
/* confirmed is when the host gave the answer: now, or before for a recorded one. */
static json_object *decorate(json_object *row, const struct f_remote *remote, int64_t confirmed, int64_t now) {
    json_object *data = f_field(row, "data"), *snapshot, *out;
    const char *code = f_string(f_field(row, "error"), "code");
    if (json_object_get_boolean(f_field(row, "ok"))) {
        struct hydra_text why = {0};
        snapshot = clone_json(data);
        if (!snapshot_holds(snapshot, &why)) {
            json_object_put(snapshot); json_object_put(row);
            return malformed_row(remote, &why);
        }
        if (confirmed >= now || !newer_cached(remote, confirmed)) cache_write(remote, snapshot, confirmed);
        connection(data, "reachable", NULL); freshness(data, confirmed, now, false); json_object_put(snapshot); f_string_add(row, "host", remote->name); return row;
    }
    {
        json_object *cache = cache_read(remote);
        if (!cache) { f_string_add(row, "host", remote->name); return row; }
        snapshot = clone_json(f_field(cache, "snapshot")); out = f_success("fleet-overview", snapshot);
        f_string_add(out, "host", remote->name); connection(f_field(out, "data"), failure_state(code), code);
        freshness(f_field(out, "data"), json_object_get_int64(f_field(cache, "last_confirmed_at")), now, true);
        json_object_object_add(f_field(out, "data"), "cached", json_object_new_boolean(true)); json_object_put(cache); json_object_put(row); return out;
    }
}

static json_object *observation_row(const struct aggregate *a, const char *name) {
    struct f_remote remote; json_object *row;
    row = f_remote_load(name, &remote) ? f_error("fleet-overview", "invalid_alias", "remote alias is unavailable") : f_observe(&remote, "overview", a->seconds);
    f_string_add(row, "host", name);
    return row;
}
static void confirmed_collect(struct aggregate *a, const char *name, json_object *row, int64_t confirmed) {
    struct f_remote remote; int64_t now = confirmed > a->now ? confirmed : a->now;
    if (!row || f_remote_load(name, &remote)) {
        json_object_put(row); row = f_error("fleet-overview", "invalid_response", "host worker did not return a valid observation"); f_string_add(row, "host", name);
    } else row = decorate(row, &remote, confirmed, now);
    if (!json_object_get_boolean(f_field(row, "ok")) || f_field(f_field(row, "data"), "cached")) a->failed = true;
    json_object_array_add(a->hosts, row);
}
static void observation_collect(struct aggregate *a, const char *name, json_object *row) {
    confirmed_collect(a, name, row, a->now);
}
/* A host whose listing is fetched in the same SSH session: the worker writes
 * both rows (f_standing_rows). */
static json_object *listed_row(const struct aggregate *a, const char *name) {
    struct f_remote remote; json_object *both, *first = NULL;
    if (revocation_blocked("transport", name)) first = revocation_error("fleet", "transport", name);
    else if (f_remote_load(name, &remote)) first = f_error("fleet", "invalid_alias", name);
    if (first) {
        both = json_object_new_object(); json_object_object_add(both, "listed", first);
        json_object_object_add(both, "observed", f_error("fleet-overview", "invalid_alias", "remote alias is unavailable"));
    } else both = f_standing_rows(&remote, a->seconds, a->ask_now);
    f_string_add(f_field(both, "listed"), "host", name); f_string_add(f_field(both, "observed"), "host", name);
    return both;
}
static void listed_collect(struct aggregate *a, const char *name, json_object *both) {
    json_object *first = json_object_get(f_field(both, "listed"));
    if (!first) { first = f_error("fleet", "worker_failed", "host worker did not return a result"); f_string_add(first, "host", name); }
    if (a->listed) json_object_array_add(a->listed, first); else json_object_put(first);
    if (f_field(both, "due")) json_object_array_add(a->due, json_object_new_string(name));
    confirmed_collect(a, name, json_object_get(f_field(both, "observed")), f_field(both, "confirmed_at") ? json_object_get_int64(f_field(both, "confirmed_at")) : a->now);
    json_object_put(both);
}
static json_object *observe_hosts(struct aggregate *a) {
    json_object *data;
    a->now = (int64_t)time(NULL);
    if (!aggregate_run(a)) return f_error("fleet-overview", "limit", "fleet observation supports at most 16 hosts and 16 workers");
    if (f_stopped) { json_object_put(a->hosts); return f_error("fleet-overview", "cancelled", "observation was interrupted; cached snapshots remain available"); }
    data = json_object_new_object();
    json_object_object_add(data, "hosts", a->hosts); json_object_object_add(data, "partial", json_object_new_boolean(a->failed));
    return f_success("fleet-overview", data);
}
json_object *f_observation_aggregate(unsigned seconds, unsigned jobs) {
    struct aggregate a = {.seconds = seconds, .jobs = jobs, .limit = OBSERVATION_CACHE_LIMIT, .row = observation_row, .collect = observation_collect};
    return observe_hosts(&a);
}
json_object *f_observation_control(unsigned seconds, bool ask_now, json_object **listed) {
    struct aggregate a = {.seconds = seconds, .jobs = F_PARALLEL, .limit = F_LIMIT, .row = listed_row, .collect = listed_collect,
        .ask_now = ask_now, .due = json_object_new_array(), .listed = listed ? json_object_new_array() : NULL};
    json_object *result = observe_hosts(&a);
    if (listed && !a.hosts) { json_object_put(a.listed); a.listed = NULL; }
    if (a.listed) json_object_array_sort(a.listed, host_order);
    if (listed) *listed = a.listed;
    f_standing_ask_later(a.due, seconds);
    json_object_put(a.due);
    return result;
}
