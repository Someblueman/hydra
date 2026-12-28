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

bool pool_name_valid(const char *name) {
    return *name >= 'a' && *name <= 'z' && strlen(name) < POOL_NAME && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") == strlen(name) &&
        !strstr(name, "__") && !strstr(name, "--");
}
/* The formatted text, whole, to free; NULL without memory. */
static char *formatted(const char *format, va_list values) {
    va_list again; char *text = NULL; int length;
    va_copy(again, values);
    length = vsnprintf(NULL, 0, format, values);
    if (length >= 0) text = malloc((size_t)length + 1);
    if (text && vsnprintf(text, (size_t)length + 1, format, again) != length) { free(text); text = NULL; }
    va_end(again);
    return text;
}
bool pool_refuse(const struct pool *pool, const char *code, const char *recovery, const char *format, ...) {
    char *message; va_list values;
    if (pool->quiet) return false;
    va_start(values, format);
    message = formatted(format, values);
    va_end(values);
    (void)f_refuse(pool->json, "pool", code, message ? message : code, recovery);
    free(message);
    return false;
}
bool pool_failed(const struct pool *pool) {
    return pool_refuse(pool, "write_failed", "check the free space and permissions of HYDRA_HOME, then inspect the pool", "the pool record could not be read or saved");
}
static bool directory_at(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}
bool pool_project(struct pool *pool) {
    const char *recovery = "run hydra init inside the repository";
    if (!f_project_id(pool->project)) return pool_refuse(pool, "not_initialized", recovery, "Hydra project identity is unavailable");
    if (f_format(pool->records, F_PATH, "%s/projects/%s", f_state_root(), pool->project) || !directory_at(pool->records) || f_path(pool->root, F_PATH, pool->records, "pools"))
        return pool_refuse(pool, "not_initialized", recovery, "Hydra project state is missing");
    f_record_copy(pool->records, "repo-root", pool->repository, F_PATH);
    return true;
}
bool pool_find(struct pool *pool, const char *name) {
    char recovery[128];
    if (!pool_name_valid(name) || f_copy(pool->name, sizeof(pool->name), name) || f_path(pool->directory, F_PATH, pool->root, name))
        return pool_refuse(pool, "invalid_input", "use lowercase letters, digits, single hyphens or underscores", "invalid pool name '%s'", name);
    if (directory_at(pool->directory)) return true;
    return !f_format(recovery, sizeof(recovery), "create it with hydra pool create %s", name) && pool_refuse(pool, "not_found", recovery, "pool '%s' does not exist", name);
}

static bool lock_name(const struct pool *pool, char name[160]) { return !f_format(name, 160, "pool_%s_%s", pool->project, pool->name); }
/* A pool has many workers, so it is waited for longer than other locks. */
bool pool_lock(const struct pool *pool) {
    char name[160], path[F_PATH], what[80]; const char *text = getenv("HYDRA_POOL_LOCK_TRIES"); long tries = 200;
    if (text && *text && strlen(text) < 9 && strspn(text, "0123456789") == strlen(text)) tries = strtol(text, NULL, 10);
    if (f_record_make(f_home, "locks") && lock_name(pool, name) && !f_format(path, sizeof(path), "%s/locks/%s.lock", f_home, name) &&
        !f_format(what, sizeof(what), "pool %s", pool->name) && f_lock_at(path, what, tries)) return true;
    return pool_refuse(pool, "busy", "retry when the other pool command finishes", "pool '%s' coordinator lock is held", pool->name);
}
void pool_unlock(const struct pool *pool) {
    char name[160];
    if (lock_name(pool, name)) f_unlock(name);
}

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
    if (f_path(path, sizeof(path), pool->directory, "order") || !(order = f_read(path, ORDER_LIMIT))) return pool_failed(pool);
    for (line = order; *line; line++) lines += *line == '\n';
    pool->tasks = calloc(lines, sizeof(*pool->tasks));
    for (line = order; pool->tasks && good && *line; line = next) {
        struct pool_task *task = &pool->tasks[pool->count];
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        if (!*line) continue;
        good = pool_name_valid(line) && !f_copy(task->id, sizeof(task->id), line) && !f_format(task->directory, F_PATH, "%s/tasks/%s", pool->directory, line) && state_read(task);
        pool->count++;
    }
    free(order);
    return pool->tasks && good ? true : pool_failed(pool);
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
    char *detail, *subject; struct hydra_text text = {0}; va_list values; bool done;
    va_start(values, format);
    detail = formatted(format, values);
    va_end(values);
    hydra_text_format(&text, "\"pool\":\"%s\",\"task_id\":", pool->name);
    if (task) f_add_json(&text, task->id); else hydra_text_add(&text, "null");
    subject = hydra_text_take(&text);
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

bool pool_digest(const char *directory, const char *name, char digest[72]) {
    char path[F_PATH], *argv[] = {(char *)"git", (char *)"hash-object", (char *)"--no-filters", (char *)"--", path, NULL}, *line;
    bool done;
    if (f_path(path, sizeof(path), directory, name)) return false;
    line = f_answer_line(argv);
    done = line && *line && !f_copy(digest, 72, line);
    free(line);
    return done;
}
bool pool_hydra(const struct pool *pool, const char *const arguments[], char **answer) {
    static const char enter[] = "cd \"$1\" && shift && exec \"$@\"";
    char *argv[16] = {(char *)"sh", (char *)"-c", (char *)enter, (char *)"sh", (char *)pool->repository, (char *)f_hydra}; size_t at = 6;
    struct f_capture cap = {0}; bool done;
    while (*arguments && at < 14) argv[at++] = (char *)*arguments++;
    if (pool->json) argv[at] = (char *)"--json";
    done = !f_run(argv, NULL, 0, 600, &cap) && !cap.status;
    if (done) { *answer = cap.out; cap.out = NULL; }
    else if (!pool->quiet) { if (cap.out) fputs(cap.out, stdout); if (cap.err) fputs(cap.err, stderr); }
    f_capture_free(&cap);
    return done;
}
