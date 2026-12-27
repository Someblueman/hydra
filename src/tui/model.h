#ifndef HYDRA_TUI_MODEL_H
#define HYDRA_TUI_MODEL_H
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define MAX_HEADS 512
#define MAX_TASKS 512
#define MAX_RECOVERY 512
#define TEXT 256
#define SOURCE_TEXT 768
#define MAX_DATA_BYTES (8U * 1024U * 1024U)

struct head {
    char remote_host[128], remote_project[SOURCE_TEXT], remote_branch[TEXT];
    char branch[TEXT], session[TEXT], profile[TEXT], group[TEXT], pr[TEXT];
    char status[32], liveness[32], declared[64], observed[64], confidence[64];
    char instance[TEXT], desired[64], source[SOURCE_TEXT], head_id[TEXT];
    char adapter[64], adapter_confidence[64], adapter_source[SOURCE_TEXT];
    char notification_source[SOURCE_TEXT];
    /* interactive, headless, or empty when an older row did not say. */
    char terminal[16];
    /* The status the current instance's agent exited with, as the head
     * launcher recorded it; empty while none is recorded. */
    char agent_exit[8];
    /* What the agent waits for: permission, question or turn (its turn is
     * over), since when (epoch seconds) and the question; empty for nothing. */
    char waiting[16], waiting_since[16], waiting_detail[TEXT];
    /* How `hydra reply` can answer it: decision, answers or prompt; empty
     * when only the terminal can. The key is the last part of its wait ID. */
    char waiting_reply[16], waiting_key[TEXT];
    /* Remote heads: the host observation's freshness and age, and whether
     * the row was retained from an earlier observation of a host that no
     * longer answers (never fresh, never an authority for actions). */
    char freshness[32], age[40];
    bool retained;
    unsigned notifications;
    unsigned events, signals, messages, claims, scopes, queue, resources, diff, gates, approved;
};

/* head.diff while git has not yet counted the changed files ("-"). */
#define DIFF_UNKNOWN UINT_MAX

struct recovery {
    char kind[64], label[TEXT], source[SOURCE_TEXT], confidence[64], action[TEXT];
};

struct host_observation {
    char name[128], state[40], error[128], connection[40], freshness[32];
    char last_confirmed[40], age[40];
    unsigned heads, tasks;
    /* Heads or tasks shown for this host come from an earlier observation. */
    bool retained;
};

struct task_observation {
    char host[128], task_id[128], run_id[128], step_id[128], attempt_id[128];
    char workspace[SOURCE_TEXT], profile[128], owner[64], state[64];
    char waiting_reason[32], waiting_detail[TEXT], next_action[TEXT];
    char receiver_observed[40], last_confirmed[40], freshness[32];
    char result_state[32], verification_state[32];
    char spec_sha256[65], cancellation[32], cancellation_scope[64], cancel_requested_at[40], request_id[128];
    unsigned pending;
    bool retained;
};

/* Which adapter a model came from: the local HYDRA_TUI stream or the fleet
 * HYDRA_FLEET_TUI stream. A composed model (local plus remote) is MODEL_UNION. */
enum model_protocol { MODEL_LOCAL, MODEL_FLEET, MODEL_UNION };

struct model {
    enum model_protocol protocol;
    struct head heads[MAX_HEADS];
    struct recovery recovery[MAX_RECOVERY];
    size_t head_count, recovery_count;
    struct host_observation hosts[16];
    size_t host_count;
    struct task_observation tasks[MAX_TASKS];
    size_t task_count;
};

/* Caller owns model and error buffers. Input FILE remains caller-owned. */
int load_model_stream(FILE *input, struct model *model, char *error, size_t error_size);
int load_fixture(const char *path, struct model *model, char *error, size_t error_size);

#endif
