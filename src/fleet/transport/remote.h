#ifndef HYDRA_FLEET_TRANSPORT_REMOTE_H
#define HYDRA_FLEET_TRANSPORT_REMOTE_H
#include "fleet/fleet.h"
#include <json-c/json.h>

struct f_remote { char name[128], target[256], hydra[F_PATH], home[F_PATH]; bool multiplex, require_existing_master;
    /* separate is the recorded opt-out from the shared connection. share is
     * set by f_remote_load alone and never persisted (transport/shared.h). */
    bool separate, share;
    /* ssh_config is persisted when an alias binds one (remote add --ssh-config,
     * finished guided setup); the remaining fields are transient discovery
     * policy, never persisted in an alias record. */
    char ssh_config[F_PATH], peer_fingerprint[256], control_path[F_PATH], ssh_log[F_PATH];
    char principal[128], project[F_PATH], accepted_host_key[256];
};
struct f_capture;
/* Inputs are borrowed; returned JSON belongs to the caller. SSH capture uses f_capture_free. */
int f_ssh(const struct f_remote *remote, const char *command, const char *input, size_t size, unsigned seconds, bool tty, struct f_capture *cap);
/* The same without a terminal, with separate bounds for connecting and for the whole run. */
int f_ssh_bounded(const struct f_remote *remote, const char *command, const char *input, size_t size,
                  unsigned connect_seconds, unsigned seconds, struct f_capture *cap);
/* Returns the fingerprint reported by the authenticated SSH peer. The value is
 * caller-owned and must be freed; no known_hosts text is treated as identity. */
/* Terminal variant of the -t path: forks ssh with the same strict options,
 * waits, restores the local terminal attributes, and stores the child exit
 * status (128+n when ssh or the local command was ended by signal n) in
 * *exit_status. seconds bounds the connection only, never the session.
 * Returns -1 (exit_status -1) when ssh could not be started or waited for;
 * an exec failure is reported as exit status 127. */
int f_ssh_interactive(const struct f_remote *remote, const char *command, unsigned seconds, int *exit_status);
/* Effective client configuration from `ssh -G [-F config] [-l principal] --
 * target` as a caller-owned object of lowercase keyword -> first value (for
 * example "hostname", "port", "hostkeyalias", "userknownhostsfile",
 * "hashknownhosts"). NULL when ssh cannot evaluate the configuration. */
json_object *f_ssh_query_config(const struct f_remote *remote, unsigned seconds);
/* Typed transport failure for a completed SSH capture (timeout, offline,
 * host_key_failed, authentication_failed, ...). Static string. */
const char *f_transport_code(const struct f_capture *cap);
/* OpenSSH's own reason for a failure: the last stderr line that is not -v
 * debug output or a success banner ("ssh: Could not resolve hostname h: ...",
 * "Permission denied (publickey).", "Connection timed out ..."), with control
 * characters replaced by '?'. Empty when there is none. */
void f_ssh_reason(const char *err, char *out, size_t size);
/* The first SHA256: fingerprint after marker in ssh output, or "". */
void f_fingerprint_after(const char *text, const char *marker, char out[256]);
/* Fingerprint of the host key (or the key of the host certificate) that an
 * ssh -v log says the peer presented; caller-owned, NULL when absent. */
char *f_peer_from_log(const char *text);
char *f_peer_fingerprint(struct f_remote *remote, unsigned seconds);
void f_peer_close(struct f_remote *remote);
bool f_target(const char *value);
int f_remote_load(const char *name, struct f_remote *remote);
int f_remote_save(const struct f_remote *remote);
int f_remote_enrolled(const struct f_remote *remote, bool publish);
json_object *f_remotes(void);
json_object *f_remote_cli(int argc, char **argv);
json_object *f_request(const struct f_remote *remote, json_object *request, unsigned seconds);
/* As f_request, for a short request that holds no secret: it goes on the remote
 * command line, which takes one round trip less than standard input. */
json_object *f_request_inline(const struct f_remote *remote, json_object *request, unsigned seconds);
/* As f_request, for a request that changes something: *lost when the answer is
 * not the receiver's own, so that the change may have been made. */
json_object *f_request_change(const struct f_remote *remote, json_object *request, unsigned seconds, bool *lost);
/* Whether directory holds an entry of exactly this name, letter case included. */
bool f_remote_stored(const char *directory, const char *filename);
/* As f_request, also expose application-protocol byte counts from the
 * completed stdin/stdout pump.  SSH framing and stderr diagnostics are not
 * included. */
json_object *f_request_measured(const struct f_remote *remote, json_object *request,
                                unsigned seconds, size_t *request_bytes,
                                size_t *response_bytes, bool *request_complete);
/* One SSH session for a handshake and then request, which must be one that
 * only reads on the receiver: the receiver answers it without waiting for
 * the caller to judge the handshake. *handshake is the handshake's answer and
 * the return value the request's, each as f_request would return it from a
 * session of its own and each the caller's. When the handshake fails (host
 * unreachable, no Hydra on the host, an error envelope) the request was not
 * answered and its answer is a copy of that failure. connect_seconds bounds
 * the connection, as the handshake's own session bounded it, and seconds the
 * whole session, as the request's own session bounded that. */
json_object *f_request_observed(const struct f_remote *remote, json_object *request, unsigned connect_seconds, unsigned seconds,
                                json_object **handshake);
/* What f_observe(remote, "handshake", ...) returns for a handshake answer,
 * which this takes over: the answer itself, or version_mismatch for a
 * receiver that is not compatible, with the alias as "host". */
json_object *f_handshake_judged(const struct f_remote *remote, json_object *handshake);
/* handshake: the whole envelope, as f_observe returns it. */
bool f_advertises(json_object *handshake, const char *capability);
/* f_request_observed for a caller that needs only yes or no from the
 * handshake: the request's answer (caller-owned) when the receiver is
 * compatible and advertises capability, NULL otherwise. */
json_object *f_request_if_capable(const struct f_remote *remote, const char *capability, json_object *request,
                                  unsigned connect_seconds, unsigned seconds);
/* Borrowed handshake data; shares the fleet observation compatibility gate. */
bool f_handshake_compatible(json_object *data);
json_object *f_observe(const struct f_remote *remote, const char *action, unsigned seconds);
/* Two observations of one host in one SSH session: the return value is what
 * f_observe(remote, action, seconds) returns and *first_result what
 * f_observe(remote, first, seconds) returns, each the caller's. Neither is
 * "handshake". *refreshes: whether the host advertises "refresh". */
json_object *f_observe_pair(const struct f_remote *remote, const char *first, const char *action, unsigned seconds, json_object **first_result, bool *refreshes);
/* The parts of an observation, shared with transport/refresh.c: the request
 * for an action, whether a value has the form of an answer, and the judgment
 * of an answer (taken over) after a good handshake (borrowed). */
json_object *f_observation_request(const char *action);
bool f_response_valid(json_object *result);
json_object *f_observation_judged(const struct f_remote *remote, const char *action, json_object *handshake, json_object *res);
json_object *f_aggregate(const char *action, unsigned seconds, unsigned jobs);
/* One task of a receiver's observation: every field present, typed and bounded. */
bool f_observation_task_valid(json_object *task);
/* Bounded remote observation aggregation with host-local stale-cache projection. */
json_object *f_observation_aggregate(unsigned seconds, unsigned jobs);
/* f_observation_aggregate for the control centre, which repeats it every few
 * seconds: a host that is off or slow is not waited for (transport/standing.h)
 * unless ask_now, a refresh the user asked for, is set. Each host's listing is
 * fetched in the same SSH session as its overview: *listed (listed may be
 * NULL) receives the rows of f_aggregate("list", ...)'s data.hosts as a
 * caller-owned array, or NULL when the aggregate is refused for its size. */
json_object *f_observation_control(unsigned seconds, bool ask_now, json_object **listed);
#endif
