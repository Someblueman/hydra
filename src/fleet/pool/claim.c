#include "fleet/pool/pool.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int64_t now(void) { return (int64_t)time(NULL); }
static bool become(struct pool_task *task, enum pool_state state) {
    task->state = state;
    return f_record_put(task->directory, "state", pool_state_names[state]);
}
static bool cancelled(const struct pool *pool, const struct pool_task *task) {
    return f_record_has(task->directory, "cancel-requested") || f_record_has(pool->directory, "cancel-requested");
}
/* Whether the task may run again without a person's decision. */
static bool may_repeat(const struct pool_task *task) {
    return f_record_is(task->directory, "idempotent", "true") && f_record_number(task->directory, "attempts") <= f_record_number(task->directory, "retry");
}
static bool gone(const char *path) { return f_present(path) == F_MISSING || !f_remove_tree(path); }
static bool end_claim(const struct pool_task *task) {
    char claim[F_PATH];
    return !f_path(claim, sizeof(claim), task->directory, "claim") && gone(claim);
}
/* After a failed attempt. A cancellation asked for earlier wins. */
static bool after_failure(struct pool *pool, struct pool_task *task, const char *source) {
    int64_t attempts = f_record_number(task->directory, "attempts"); bool again = may_repeat(task);
    if (cancelled(pool, task)) return become(task, POOL_CANCELLED) && pool_event(pool, task, "task.cancelled", "%s", source);
    return become(task, again ? POOL_READY : POOL_FAILED) && pool_event(pool, task, again ? "task.retrying" : "task.failed", "%s attempts=%" PRId64, source, attempts);
}
static bool succeeded(struct pool *pool, struct pool_task *task, const char *source) {
    return become(task, POOL_SUCCEEDED) && pool_event(pool, task, "task.succeeded", "%s", source);
}

/* What the records say about an attempt whose worker is gone. An outcome that
 * the worker saved before it stopped stands; so does the end of the workflow
 * run that it started. Anything else is unknown. */
struct evidence { char outcome[16]; const char *source; };
static bool evidence_of(const struct pool *pool, const struct pool_task *task, const char *attempt, struct evidence *found) {
    char run[64], path[F_PATH], state[32];
    *found = (struct evidence){"unknown", "unknown"};
    if (f_record_is(attempt, "source", "worker")) {
        f_record_copy(attempt, "outcome", found->outcome, sizeof(found->outcome));
        found->source = "worker";
        return true;
    }
    pool_run_of(task, run);
    if (!*run) return true;
    if (!f_record_put(attempt, "run-id", run) || f_format(path, sizeof(path), "%s/workflows/runs/%s", pool->by.records, run)) return false;
    f_record_copy(path, "state", state, sizeof(state));
    if (!strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled"))
        *found = (struct evidence){"failed", "workflow-record"};
    return strcmp(state, "succeeded") || !f_copy(found->outcome, sizeof(found->outcome), state);
}
/* Nothing is run again here: a task that may repeat goes back in the queue,
 * any other waits for a decision. */
static bool unknown_outcome(struct pool *pool, struct pool_task *task) {
    if (!cancelled(pool, task) && may_repeat(task)) return become(task, POOL_READY) && pool_event(pool, task, "task.retrying", "stale_owner_unknown_outcome");
    return become(task, POOL_RECOVERY) && pool_event(pool, task, "task.recovery_required", "unknown_outcome");
}
static bool resolve_stale(struct pool *pool, struct pool_task *task) {
    char attempt[F_PATH]; struct evidence found;
    if (!pool_attempt(task, attempt) || !evidence_of(pool, task, attempt, &found)) return false;
    if (!f_record_put_number(attempt, "stale-at", now()) || !f_record_put(attempt, "outcome", found.outcome) || !f_record_put(attempt, "source", found.source)) return false;
    if (!end_claim(task) || !pool_event(pool, task, "task.stale_owner", "outcome=%s source=%s", found.outcome, found.source)) return false;
    if (!strcmp(found.outcome, "succeeded")) return succeeded(pool, task, found.source);
    if (!strcmp(found.outcome, "failed")) return after_failure(pool, task, found.source);
    return unknown_outcome(pool, task);
}

/* 24 hexadecimal digits that nobody can guess. */
static bool new_token(char token[25]) {
    FILE *random = fopen("/dev/urandom", "rb"); unsigned char bytes[12]; bool done;
    if (!random) return false;
    done = fread(bytes, 1, sizeof(bytes), random) == sizeof(bytes);
    fclose(random);
    for (size_t i = 0; done && i < sizeof(bytes); i++) done = !f_format(token + 2 * i, 3, "%02x", bytes[i]);
    return done;
}
/* The claim is made aside and appears whole, before the task says claimed.
 * pid and host are those of a lock's owner record. */
static bool write_claim(const struct pool_claim *claim, const char *aside, const char *attempt, int64_t number) {
    char host[256], pid[32] = "", what[F_RECORD_NAME + 16]; int64_t at = now();
    if (gethostname(host, sizeof(host))) return false;
    host[sizeof(host) - 1] = '\0';
    if (claim->owner && f_format(pid, sizeof(pid), "%" PRId64, claim->owner)) return false;
    return !f_format(what, sizeof(what), "pool task %s", claim->task->id) && f_record_put(aside, "pid", pid) && f_record_put(aside, "host", host) &&
        f_record_put_number(aside, "created_at", at) && f_record_put(aside, "operation", what) && f_record_put(aside, "worker", claim->worker) &&
        f_record_put(aside, "token", claim->token) && f_record_put_number(aside, "attempt", number) && f_record_put_number(aside, "expires-at", at + claim->lease) &&
        f_record_put(attempt, "worker", claim->worker) && f_record_put_number(attempt, "claimed-at", at);
}
static bool take(struct pool *pool, struct pool_claim *claim) {
    struct pool_task *task = claim->task; char aside[F_PATH], place[F_PATH], attempt[F_PATH]; int64_t number = f_record_number(task->directory, "attempts") + 1;
    if (f_path(aside, sizeof(aside), task->directory, "claim.tmp") || f_path(place, sizeof(place), task->directory, "claim")) return false;
    if (f_format(attempt, sizeof(attempt), "%s/attempt-%" PRId64, task->directory, number)) return false;
    /* A worker that stopped while it claimed this task can have left either. */
    if (!gone(aside) || !gone(place) || f_mkdirs(aside) || f_mkdirs(attempt) || !new_token(claim->token)) return false;
    if (!write_claim(claim, aside, attempt, number) || rename(aside, place)) { (void)f_remove_tree(aside); return false; }
    return f_record_put_number(task->directory, "attempts", number) && become(task, POOL_CLAIMED) &&
        pool_event(pool, task, "task.claimed", "worker=%s attempt=%" PRId64, claim->worker, number);
}
static const char *nothing_to_claim(const struct pool *pool) {
    if (f_record_has(pool->directory, "cancel-requested")) return "pool_cancelled";
    if ((int64_t)pool_count(pool, POOL_CLAIMED) >= f_record_number(pool->directory, "max-outstanding")) return "outstanding_limit";
    if (pool_count(pool, POOL_READY)) return NULL;
    return f_record_number(pool->directory, "expansion-open") ? "unsealed" : "none";
}
bool pool_claim(struct pool *pool, struct pool_claim *claim) {
    size_t at = 0;
    claim->task = NULL; claim->reconciled = 0;
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->tasks[i].state != POOL_CLAIMED || !pool_claim_stale(&pool->tasks[i])) continue;
        if (!resolve_stale(pool, &pool->tasks[i])) return f_say_failed(&pool->by);
        claim->reconciled++;
    }
    if ((claim->reason = nothing_to_claim(pool))) return true;
    while (pool->tasks[at].state != POOL_READY) at++;
    claim->task = &pool->tasks[at];
    return take(pool, claim) ? true : f_say_failed(&pool->by);
}

/* Whether the caller still owns the task: its claim may have been found stale
 * and given to another since. */
static bool owned(const struct pool *pool, const struct pool_task *task, const char *token) {
    char claim[F_PATH];
    if (task->state != POOL_CLAIMED)
        return f_say_no(&pool->by, "not_claimed", "claim it with hydra pool claim", "task '%s' is not claimed (state: %s)", task->id, pool_state_names[task->state]);
    if (*token && !f_path(claim, sizeof(claim), task->directory, "claim") && f_record_is(claim, "token", token)) return true;
    return f_say_no(&pool->by, "stale_owner", "the claim was reconciled or re-issued; stop this worker's work on it", "claim token does not match the live claim of task '%s'", task->id);
}
bool pool_renew(struct pool *pool, struct pool_task *task, const char *token, int64_t lease) {
    char claim[F_PATH];
    if (!owned(pool, task, token)) return false;
    return !f_path(claim, sizeof(claim), task->directory, "claim") && f_record_put_number(claim, "expires-at", now() + lease) ? true : f_say_failed(&pool->by);
}
bool pool_complete(struct pool *pool, struct pool_task *task, const char *token, const char *outcome, const char *run) {
    char attempt[F_PATH]; bool done;
    if (!owned(pool, task, token)) return false;
    done = pool_attempt(task, attempt) && f_record_put(attempt, "outcome", outcome) && f_record_put(attempt, "source", "worker") &&
        f_record_put_number(attempt, "completed-at", now()) && (!*run || f_record_put(attempt, "run-id", run)) && end_claim(task) &&
        (!strcmp(outcome, "succeeded") ? succeeded(pool, task, "worker") : after_failure(pool, task, "worker"));
    return done ? true : f_say_failed(&pool->by);
}

static bool decided(const char *attempt, const char *outcome, const char *by) {
    struct hydra_text text = {0}; char *decision; bool done;
    hydra_text_format(&text, "%s by %s", outcome, by);
    decision = hydra_text_take(&text);
    done = decision && f_record_put(attempt, "decision", decision);
    free(decision);
    return done;
}
static bool repair(struct pool *pool, struct pool_task *task, const char *attempt, const char *by) {
    int64_t round = f_record_number(pool->directory, "repair-rounds") + 1, most = f_record_number(pool->directory, "max-repair-rounds");
    if (round > most) return f_say_no(&pool->by, "repair_exhausted", "decide succeeded or failed, or create a new pool", "pool used its sealed maximum of %" PRId64 " repair round(s)", most);
    return f_record_put_number(pool->directory, "repair-rounds", round) && decided(attempt, "retry", by) && become(task, POOL_READY) &&
        pool_event(pool, task, "task.retrying", "operator=%s repair_round=%" PRId64, by, round) ? true : f_say_failed(&pool->by);
}
bool pool_resolve(struct pool *pool, struct pool_task *task, const char *outcome, const char *by) {
    char attempt[F_PATH]; bool good = !strcmp(outcome, "succeeded");
    if (task->state != POOL_RECOVERY)
        return f_say_no(&pool->by, "invalid_state", "operator decisions apply to recovery-required tasks only", "task '%s' is not recovery-required (state: %s)", task->id, pool_state_names[task->state]);
    if (!pool_attempt(task, attempt)) return f_say_failed(&pool->by);
    if (!strcmp(outcome, "retry")) return repair(pool, task, attempt, by);
    return f_record_put(attempt, "outcome", outcome) && f_record_put(attempt, "source", "operator") && decided(attempt, outcome, by) &&
        f_record_put_number(attempt, "completed-at", now()) && become(task, good ? POOL_SUCCEEDED : POOL_FAILED) &&
        pool_event(pool, task, good ? "task.succeeded" : "task.failed", "operator=%s", by) ? true : f_say_failed(&pool->by);
}
