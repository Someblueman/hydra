#ifndef HYDRA_FLEET_POOL_POOL_H
#define HYDRA_FLEET_POOL_POOL_H
#include "fleet/fleet.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "hydra_text.h"
#include <stdint.h>

/* Task pools: tasks in files, within bounds that are fixed when the pool is
 * made. Tasks join the open expansion and can be claimed once it is sealed.
 *
 *   pools/<pool>/                  manifest.json, the bounds, the counts, order
 *   pools/<pool>/expansions/<n>/   tasks, manifest.json, state
 *   pools/<pool>/tasks/<task>/     state, definition, argv, claim/, attempt-<n>/
 *
 * Every change is made under the pool's lock. Nothing is run here: a claimed
 * task goes through `hydra workflow run` or `hydra exec` (run.c). */
enum pool_state { POOL_PENDING, POOL_READY, POOL_CLAIMED, POOL_SUCCEEDED, POOL_FAILED, POOL_CANCELLED, POOL_RECOVERY, POOL_STATES };
extern const char *const pool_state_names[POOL_STATES];
/* The bounds in the order of the manifest. */
enum pool_bound { POOL_MAX_TASKS, POOL_MAX_OUTSTANDING, POOL_MAX_EXPANSIONS, POOL_MAX_BYTES, POOL_MAX_REPAIRS, POOL_LEASE, POOL_RETRY, POOL_BOUNDS };
extern const struct pool_bound_rule { const char *option, *file, *key; int64_t least, most, usual; } pool_bound_rules[POOL_BOUNDS];

struct pool_task { char id[F_RECORD_NAME], directory[F_PATH]; enum pool_state state; };
struct pool {
    struct f_caller by;
    char root[F_PATH];                 /* where the project's pools are */
    char name[F_RECORD_NAME], directory[F_PATH];
    struct pool_task *tasks; size_t count;
};

/* store.c */
/* Which pool; refuses when there is none of that name. */
HYDRA_MUST_USE bool pool_find(struct pool *pool, const char *name);
HYDRA_MUST_USE bool pool_lock(const struct pool *pool);
void pool_unlock(const struct pool *pool);
/* Reads the tasks and their states. */
HYDRA_MUST_USE bool pool_load(struct pool *pool);
void pool_close(struct pool *pool);
struct pool_task *pool_task(const struct pool *pool, const char *id);
size_t pool_count(const struct pool *pool, enum pool_state state);
/* The directory of the task's latest attempt. */
HYDRA_MUST_USE bool pool_attempt(const struct pool_task *task, char path[F_PATH]);
/* The workflow run that the latest attempt started; "" when none is known. */
void pool_run_of(const struct pool_task *task, char run[64]);
/* task may be NULL for an event of the pool. */
HYDRA_MUST_USE bool pool_event(const struct pool *pool, const struct pool_task *task, const char *type, const char *format, ...) HYDRA_PRINTF(4, 5);
/* A claim without a claim record, past its lease or of a process that is gone. */
bool pool_claim_stale(const struct pool_task *task);

/* change.c; all but pool_create need the lock. They say why they refuse. */
struct pool_definition { const char *id, *kind, *text; bool idempotent; int64_t retry; char **argv; int argc; };
HYDRA_MUST_USE bool pool_create(struct pool *pool, const char *name, const int64_t bounds[POOL_BOUNDS]);
HYDRA_MUST_USE bool pool_add(struct pool *pool, const struct pool_definition *definition, char id[F_RECORD_NAME]);
HYDRA_MUST_USE bool pool_seal(struct pool *pool, int64_t *expansion);
HYDRA_MUST_USE bool pool_cancel_task(struct pool *pool, struct pool_task *task, const char **result);
HYDRA_MUST_USE bool pool_cancel(struct pool *pool, size_t *cancelled, size_t *signalled);

/* claim.c; all need the lock. */
struct pool_claim { const char *worker; int64_t owner, lease; /* owner 0: none */
    struct pool_task *task; const char *reason; char token[25]; size_t reconciled; };
/* Ends the claims that are stale, then gives out the first task that is ready.
 * claim->task is NULL when there is none, and reason says why. */
HYDRA_MUST_USE bool pool_claim(struct pool *pool, struct pool_claim *claim);
HYDRA_MUST_USE bool pool_renew(struct pool *pool, struct pool_task *task, const char *token, int64_t lease);
/* outcome is "succeeded" or "failed"; run is "" when none is known. */
HYDRA_MUST_USE bool pool_complete(struct pool *pool, struct pool_task *task, const char *token, const char *outcome, const char *run);
/* A person's decision about a task whose outcome is unknown; also "retry". */
HYDRA_MUST_USE bool pool_resolve(struct pool *pool, struct pool_task *task, const char *outcome, const char *by);

/* show.c */
void pool_print_task(const struct pool_task *task);
void pool_print_status(const struct pool *pool);  /* the data of a JSON answer */
void pool_show_status(const struct pool *pool);
int pool_list(struct pool *pool);

/* run.c: claims and runs tasks until none is left. most 0: all of them. */
int pool_work(struct pool *pool, const char *worker, int64_t most, int64_t lease);

int pool_command(int argc, char **argv);
#endif
