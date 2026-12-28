#ifndef HYDRA_AGENT_H
#define HYDRA_AGENT_H
#include "fleet/fleet.h"
#include "fleet/support/json.h"
#include "hydra_text.h"

struct f_capture;

#define AGENT_ARGS 128U
#define AGENT_PROMPT_LIMIT 65536U
#define AGENT_EVENT_LIMIT 32768U
#define AGENT_EVENTS 1024U
#define AGENT_OUTPUT_LIMIT (1024U * 1024U)
#define AGENT_DIAGNOSTIC_LIMIT 4096U
/* All returned JSON objects are owned by the caller. */
json_object *agent_profile(const char *name);
json_object *agent_profile_validate(json_object *input);
json_object *agent_profile_cli(int argc, char **argv);
/* The ID of the one agent run whose result hydra exec --json saved at path. */
HYDRA_MUST_USE bool agent_run_of(const char *path, char id[64]);
json_object *agent_capabilities(json_object *profile);
json_object *agent_probe(json_object *profile);
bool agent_capability(json_object *profile, const char *capability);
bool agent_builtin(const char *name);
/* The built-in agents in order; NULL after the last. */
const char *agent_builtin_name(size_t at);
bool agent_name(const char *name);
/* Recorded agent locations ($HYDRA_HOME/agents/locations/EXECUTABLE), which
 * hydra agent locate shows and changes. A path is valid when it is absolute, ends in
 * /executable, names an executable regular file (symlinks are followed but the
 * invoked name is kept), the entry and its target belong to the user or root,
 * and the target is not group- or world-writable. The record file itself must
 * be a regular non-symlink file owned by the user and not group- or
 * world-writable. Executable resolution is PATH first, then a valid record. */
bool agent_location_name(const char *executable);
bool agent_location_valid(const char *executable, const char *path);
/* Why the path is not valid for the executable, or NULL when it is. */
const char *agent_location_wrong(const char *executable, const char *path);
/* Whether path is a file that can run. */
bool agent_program(const char *path);
/* Caller-owned recorded path, or NULL. */
char *agent_location_recorded(const char *executable);
/* Where the program is: the first executable file in PATH, else its recorded
 * location; an absolute path when that can run. The directory is the one PATH
 * names, or without its links when canonical. Caller-owned, or NULL. */
char *agent_executable(const char *executable, bool canonical);
/* The same in PATH only. */
char *agent_on_path(const char *executable, bool canonical);
/* Remote inventory client (agent_inventory.c). remote is borrowed.
 * agent_remote_inventory returns a caller-owned copy of the receiver's
 * agent-inventory data, or NULL when the receiver lacks the capability or
 * answered invalidly. Rows and locations are borrowed from the inventory. */
struct f_remote;
bool agent_remote_capability(const struct f_remote *remote, const char *capability, unsigned seconds);
json_object *agent_remote_request(const struct f_remote *remote, const char *action, const char *const *args, unsigned seconds);
json_object *agent_remote_inventory(const struct f_remote *remote, unsigned seconds);
json_object *agent_inventory_row(json_object *inventory, const char *executable);
/* Absolute path to run: the PATH hit, the valid record, or the single
 * recordable candidate of a found_off_path row; NULL otherwise. */
const char *agent_inventory_location(json_object *row);
/* Argument strings belong to the returned JSON array; keep it alive while used. */
json_object *agent_arguments(json_object *profile, const char *mode, json_object *values);
/* Adds the options that let a built-in agent work on its own, with its own
 * guard on, to args (the launch or resume arguments). Returns the added
 * options, owned by the caller; NULL when it needs none or the profile is
 * the user's own; failed is set when they could not be added. */
json_object *agent_permissions(const char *name, json_object *args, bool *failed);
json_object *agent_run_cli(int argc, char **argv);
/* How the work stands after an event: the last one that says so counts. */
enum agent_end { AGENT_NOT_ENDED, AGENT_ENDED_WELL, AGENT_ENDED_BADLY };
struct agent_event {
    const char *kind, *status, *session, *text, *permission;
    json_object *usage;
    bool usage_adds; /* the usage is of one call, not of all so far */
    enum agent_end ended;
};
/* Event strings borrow the input; usage is owned and must be released. */
int agent_decode(const char *adapter, json_object *input, struct agent_event *event);
/* Whether the provider always says how its work ended. */
bool agent_reports_end(const char *adapter);
struct agent_stream {
    const char *adapter, *branch, *instance, *current_path;
    char session[129];
    char *answer;
    size_t consumed, received, line_start;
    /* The first keep bytes of stdout and stderr stay in the capture; of what
     * follows only undecoded output does. dropped counts what left it, of
     * which undecoded belongs to the diagnostic's stdout. */
    size_t keep[2], dropped[2], undecoded;
    enum agent_end ended;
    bool malformed, stale, permission, session_seen, events_truncated;
    json_object *events, *usage;
    /* A model or effort the provider itself reported in its event stream. */
    char observed_model[97], observed_effort[33];
    /* Provider status is heuristic and only the latest matters: recorded is the
     * last status the shell accepted for this run, pending the latest one the
     * provider reported. A lost observation never stops the worker; it keeps
     * the count, the last failed ingest's exit status, deadline and bounded
     * stderr (owned excerpt), and waits retry_at before trying again. */
    char recorded_status[16], pending_status[16];
    long long retry_at;
    size_t observation_failures;
    int observation_exit;
    bool observation_timed_out;
    json_object *observation_error;
};
void agent_observe(void *context, const char *text, size_t size);
/* Lets decoded and surplus output leave the capture (f_control.release). */
size_t agent_release(void *context, int stream, size_t used, size_t *from);
/* One last attempt to record a pending status after the provider exits. */
void agent_observe_final(struct agent_stream *stream);
bool agent_stop(void *context);
/* Caller-owned provider configuration record, or NULL; see agent_config.c. */
json_object *agent_configuration(json_object *profile, json_object *args);
/* The "model" or "reasoning_effort" of an agent receipt: what the provider
 * reported, or else what was configured; NULL when neither is recorded. */
const char *agent_receipt_setting(json_object *receipt, const char *configured);
/* A summary of the receipt agent.json as tab separated fields without a line
 * end: profile, state, exit status, started, finished, version, model and
 * effort (each with observed or configured), tokens in, cached and out, cost,
 * and where the configuration came from. False for no receipt. */
HYDRA_MUST_USE bool agent_receipt_row(const char *path, struct hydra_text *row);
/* The last events of a provider's output, readable, a line each. source is a
 * profile or an adapter, such as codex-jsonl. */
HYDRA_MUST_USE bool agent_stream_lines(const char *source, const char *path, size_t limit, struct hydra_text *out);
/* agent-view stream-view PROFILE FILE LINES */
json_object *agent_view_cli(int argc, char **argv);
int agent_retain(const char *head, const char *run, const struct f_capture *capture);
/* Bounded UTF-8-safe excerpt {text,bytes,truncated} of size bytes, or NULL when
 * empty; dropped more bytes followed text and are counted only. An excerpt of
 * output that was cut needs its first AGENT_EXCERPT_SOURCE bytes. */
#define AGENT_EXCERPT_SOURCE (AGENT_DIAGNOSTIC_LIMIT + 4U)
json_object *agent_excerpt_of(const char *text, size_t size, size_t dropped);
json_object *agent_excerpt(const char *text, size_t size);
/* Adds "diagnostic" to a failed receipt (undecoded stdout and stderr excerpts)
 * and to any receipt whose status observations could not all be recorded. */
/* The provider ended without the event that says how its work went. */
bool agent_unfinished(const struct agent_stream *stream);
void agent_diagnose(json_object *record, const struct agent_stream *stream, const struct f_capture *cap, int status);
#endif
