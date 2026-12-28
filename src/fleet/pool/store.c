#include "fleet/pool/pool.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define ORDER_LIMIT (1024U * 1024U)
const char *const pool_state_names[POOL_STATES] = {"pending", "ready", "claimed", "succeeded", "failed", "cancelled", "recovery-required"};
const struct pool_bound_rule pool_bound_rules[POOL_BOUNDS] = {
    {"--max-tasks", "max-tasks", "max_tasks", 1, 1024, 64}, {"--max-outstanding", "max-outstanding", "max_outstanding", 1, 16, 1},
    {"--max-expansions", "max-expansions", "max_expansions", 1, 64, 8}, {"--max-artifact-bytes", "max-artifact-bytes", "max_artifact_bytes", 1, 1048576, 65536},
    {"--max-repair-rounds", "max-repair-rounds", "max_repair_rounds", 0, 10, 0}, {"--lease", "lease-seconds", "lease_seconds", 1, 86400, 300},
    {"--retry", "retry", "retry", 0, 10, 0}};

bool pool_find(struct pool *pool, const char *name) {
    char recovery[128];
    if (!f_record_name(name) || f_copy(pool->name, sizeof(pool->name), name) || f_path(pool->directory, F_PATH, pool->root, name))
        return f_say_no(&pool->by, "invalid_input", "use lowercase letters, digits, single hyphens or underscores", "invalid pool name '%s'", name);
    if (f_present(pool->directory) == F_FOUND) return true;
    return !f_format(recovery, sizeof(recovery), "create it with hydra pool create %s", name) && f_say_no(&pool->by, "not_found", recovery, "pool '%s' does not exist", name);
}

bool pool_lock(const struct pool *pool) {
    return f_caller_lock(&pool->by, "pool", pool->name) || f_say_no(&pool->by, "busy", "retry when the other pool command finishes", "pool '%s' coordinator lock is held", pool->name);
}
void pool_unlock(const struct pool *pool) { f_caller_unlock(&pool->by, "pool", pool->name); }

static bool state_read(struct pool_task *task) {
    char name[32]; size_t state = 0;
    f_record_copy(task->directory, "state", name, sizeof(name));
    while (state < POOL_STATES && strcmp(name, pool_state_names[state])) state++;
    task->state = (enum pool_state)state;
    return state < POOL_STATES;
}
bool pool_load(struct pool *pool) {
    char path[F_PATH], *order, *line, *next; size_t lines = 1; bool good = true;
    free(pool->tasks); pool->tasks = NULL; pool->count = 0;
    if (f_path(path, sizeof(path), pool->directory, "order") || !(order = f_read(path, ORDER_LIMIT))) return f_say_failed(&pool->by);
    for (line = order; *line; line++) lines += *line == '\n';
    pool->tasks = calloc(lines, sizeof(*pool->tasks));
    for (line = order; pool->tasks && good && *line; line = next) {
        struct pool_task *task = &pool->tasks[pool->count];
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        if (!*line) continue;
        good = f_record_name(line) && !f_copy(task->id, sizeof(task->id), line) && !f_format(task->directory, F_PATH, "%s/tasks/%s", pool->directory, line) && state_read(task);
        pool->count++;
    }
    free(order);
    return pool->tasks && good ? true : f_say_failed(&pool->by);
}
void pool_close(struct pool *pool) { free(pool->tasks); pool->tasks = NULL; pool->count = 0; }
struct pool_task *pool_task(const struct pool *pool, const char *id) {
    for (size_t i = 0; i < pool->count; i++) if (!strcmp(pool->tasks[i].id, id)) return &pool->tasks[i];
    return NULL;
}
size_t pool_count(const struct pool *pool, enum pool_state state) {
    size_t count = 0;
    for (size_t i = 0; i < pool->count; i++) count += pool->tasks[i].state == state;
    return count;
}
bool pool_attempt(const struct pool_task *task, char path[F_PATH]) {
    return !f_format(path, F_PATH, "%s/attempt-%lld", task->directory, (long long)f_record_number(task->directory, "attempts"));
}
void pool_run_of(const struct pool_task *task, char run[64]) {
    char attempt[F_PATH];
    *run = '\0';
    if (!pool_attempt(task, attempt)) return;
    f_record_copy(attempt, "run-id", run, 64);
    if (!*run && f_record_is(task->directory, "kind", "workflow")) f_record_copy(attempt, "stdout", run, 64);
    if (!f_valid_id(run, "run_")) *run = '\0';
}

bool pool_event(const struct pool *pool, const struct pool_task *task, const char *type, const char *format, ...) {
    struct hydra_text text = {0}, said = {0}; char *subject, *detail; va_list values; bool done;
    va_start(values, format);
    hydra_text_values(&said, format, values);
    va_end(values);
    hydra_text_format(&text, "\"pool\":\"%s\",\"task_id\":", pool->name);
    if (task) f_add_json(&text, task->id); else hydra_text_add(&text, "null");
    subject = hydra_text_take(&text); detail = hydra_text_take(&said);
    done = subject && detail && f_record_log(pool->directory, subject, type, detail);
    free(subject); free(detail);
    return done;
}
bool pool_claim_stale(const struct pool_task *task) {
    char claim[F_PATH]; int64_t until;
    if (f_path(claim, sizeof(claim), task->directory, "claim")) return false;
    until = f_record_number(claim, "expires-at");
    return !until || (int64_t)time(NULL) > until || f_lock_stale(claim);
}
