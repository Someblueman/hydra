#include "fleet/pool/pool.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static bool save(const char *directory, const char *name, struct hydra_text *text) {
    char path[F_PATH], *bytes = hydra_text_take(text); bool done;
    done = bytes && !f_path(path, sizeof(path), directory, name) && !f_write(path, bytes, strlen(bytes), true);
    free(bytes);
    return done;
}
static bool empty_file(const char *directory, const char *name) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_write(path, "", 0, true);
}
/* A line at the end of a list that only the lock's holder changes. */
static bool add_line(const char *directory, const char *name, const char *line) {
    char path[F_PATH], text[F_RECORD_NAME + 1]; int fd; bool done;
    if (f_path(path, sizeof(path), directory, name) || f_format(text, sizeof(text), "%s\n", line)) return false;
    if ((fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0) return false;
    done = !f_append(fd, text, strlen(text), false);
    return !close(fd) && done;
}

static bool write_manifest(const struct pool *pool, const char *directory, const int64_t bounds[POOL_BOUNDS], int64_t now) {
    struct hydra_text text = {0}; char digest[72];
    hydra_text_format(&text, "{\"schema_version\":1,\"pool\":\"%s\",\"project_id\":\"%s\",\"created_at\":%" PRId64 ",\"bounds\":{", pool->name, pool->by.project, now);
    for (size_t i = 0; i < POOL_BOUNDS; i++) hydra_text_format(&text, "%s\"%s\":%" PRId64, i ? "," : "", pool_bound_rules[i].key, bounds[i]);
    hydra_text_add(&text, "}}\n");
    return save(directory, "manifest.json", &text) && f_record_digest(directory, "manifest.json", digest) && f_record_put(directory, "manifest-digest", digest);
}
static bool write_pool(const struct pool *pool, const char *directory, const int64_t bounds[POOL_BOUNDS]) {
    static const char *const counts[] = {"task-count", "expansion-count", "artifact-bytes", "repair-rounds"};
    int64_t now = (int64_t)time(NULL);
    bool done = f_record_make(directory, "tasks") && f_record_make(directory, "expansions") && empty_file(directory, "order") && empty_file(directory, "events.jsonl") &&
        write_manifest(pool, directory, bounds, now) && f_record_put(directory, "schema-version", "1") && f_record_put(directory, "pool-id", pool->name) &&
        f_record_put(directory, "project-id", pool->by.project) && f_record_put(directory, "state", "active") && f_record_put_number(directory, "created-at", now) &&
        f_record_put(directory, "expansion-open", "");
    for (size_t i = 0; done && i < POOL_BOUNDS; i++) done = f_record_put_number(directory, pool_bound_rules[i].file, bounds[i]);
    for (size_t i = 0; done && i < sizeof(counts) / sizeof(counts[0]); i++) done = f_record_put_number(directory, counts[i], 0);
    return done;
}
/* The pool appears whole or not at all. rename does not replace a directory
 * that has anything in it, so of two that make the same pool one fails. */
bool pool_create(struct pool *pool, const char *name, const int64_t bounds[POOL_BOUNDS]) {
    char temporary[F_PATH], digest[72], recovery[128];
    if (!f_record_name(name) || f_copy(pool->name, sizeof(pool->name), name) || f_path(pool->directory, F_PATH, pool->root, name))
        return f_say_no(&pool->by, "invalid_input", "use lowercase letters, digits, single hyphens or underscores", "invalid pool name '%s'", name);
    if (f_present(pool->directory) != F_MISSING)
        return !f_format(recovery, sizeof(recovery), "inspect it with hydra pool status %s", name) && f_say_no(&pool->by, "already_exists", recovery, "pool '%s' already exists", name);
    if (f_mkdirs(pool->root) || f_path(temporary, sizeof(temporary), pool->root, ".pool.XXXXXX") || !mkdtemp(temporary)) return f_say_failed(&pool->by);
    if (!write_pool(pool, temporary, bounds) || rename(temporary, pool->directory)) { (void)f_remove_tree(temporary); return f_say_failed(&pool->by); }
    f_record_copy(pool->directory, "manifest-digest", digest, sizeof(digest));
    return pool_event(pool, NULL, "pool.created", "manifest=%s", digest) ? true : f_say_failed(&pool->by);
}

static bool expansion_path(const struct pool *pool, int64_t number, char path[F_PATH]) {
    return !f_format(path, F_PATH, "%s/expansions/%" PRId64, pool->directory, number);
}
/* The number of the expansion that takes new tasks, opened when there is none. */
static bool open_expansion(struct pool *pool, int64_t *number) {
    char path[F_PATH]; int64_t most = f_record_number(pool->directory, "max-expansions");
    if ((*number = f_record_number(pool->directory, "expansion-open"))) return true;
    *number = f_record_number(pool->directory, "expansion-count") + 1;
    if (*number > most)
        return f_say_no(&pool->by, "growth_exhausted", "create a new pool with a larger max-expansions bound", "pool already used its sealed maximum of %" PRId64 " expansion(s)", most);
    return (expansion_path(pool, *number, path) && !f_mkdirs(path) && f_record_put(path, "state", "open") && empty_file(path, "tasks") &&
        f_record_put_number(pool->directory, "expansion-count", *number) && f_record_put_number(pool->directory, "expansion-open", *number) &&
        pool_event(pool, NULL, "expansion.opened", "expansion=%" PRId64, *number)) ? true : f_say_failed(&pool->by);
}
static bool write_task(const char *directory, const struct pool_definition *definition, const char *id, int64_t sequence, int64_t expansion, int64_t bytes) {
    struct hydra_text argv = {0};
    for (int i = 0; i < definition->argc; i++) { hydra_text_add(&argv, definition->argv[i]); hydra_text_add(&argv, "\n"); }
    return save(directory, "argv", &argv) && f_record_put(directory, "task-id", id) && f_record_put_number(directory, "sequence", sequence) &&
        f_record_put(directory, "state", "pending") && f_record_put(directory, "kind", definition->kind) && f_record_put(directory, "definition", definition->text) &&
        f_record_put(directory, "idempotent", definition->idempotent ? "true" : "false") && f_record_put_number(directory, "retry", definition->retry) &&
        f_record_put_number(directory, "attempts", 0) && f_record_put_number(directory, "expansion", expansion) && f_record_put_number(directory, "bytes", bytes) &&
        f_record_put_number(directory, "created-at", (int64_t)time(NULL));
}
static bool place_task(struct pool *pool, const struct pool_definition *definition, const char *id, int64_t sequence, int64_t expansion, int64_t bytes) {
    char tasks[F_PATH], temporary[F_PATH], path[F_PATH];
    if (f_path(tasks, sizeof(tasks), pool->directory, "tasks") || f_path(path, sizeof(path), tasks, id)) return f_say_failed(&pool->by);
    if (f_present(path) != F_MISSING) return f_say_no(&pool->by, "already_exists", "choose another --id", "task '%s' already exists in this pool", id);
    if (f_path(temporary, sizeof(temporary), tasks, ".task.XXXXXX") || !mkdtemp(temporary)) return f_say_failed(&pool->by);
    if (write_task(temporary, definition, id, sequence, expansion, bytes) && !rename(temporary, path)) return true;
    (void)f_remove_tree(temporary);
    return f_say_failed(&pool->by);
}
/* The bytes that the definition takes from the pool's budget, or -1. */
static int64_t definition_bytes(const struct pool *pool, const struct pool_definition *definition) {
    int64_t bytes = (int64_t)strlen(definition->text) + 1;
    for (int i = 0; i < definition->argc; i++) {
        if (strchr(definition->argv[i], '\n')) { (void)f_say_no(&pool->by, "invalid_input", "pass each argument separately", "argv elements cannot contain newlines"); return -1; }
        bytes += (int64_t)strlen(definition->argv[i]) + 1;
    }
    return bytes;
}
bool pool_add(struct pool *pool, const struct pool_definition *definition, char id[F_RECORD_NAME]) {
    int64_t sequence = f_record_number(pool->directory, "task-count") + 1, most = f_record_number(pool->directory, "max-tasks");
    int64_t used = f_record_number(pool->directory, "artifact-bytes"), bytes, expansion; char path[F_PATH]; struct pool_task task = {.state = POOL_PENDING};
    if (!f_record_is(pool->directory, "state", "active")) return f_say_no(&pool->by, "pool_cancelled", "create a new pool", "pool is cancelled; it accepts no new tasks");
    if (sequence > most) return f_say_no(&pool->by, "growth_exhausted", "create a new pool with a larger max-tasks bound", "pool already holds its sealed maximum of %" PRId64 " task(s)", most);
    if ((bytes = definition_bytes(pool, definition)) < 0) return false;
    if (used + bytes > f_record_number(pool->directory, "max-artifact-bytes"))
        return f_say_no(&pool->by, "artifact_bytes_exhausted", "create a new pool with a larger max-artifact-bytes bound", "task definitions would exceed the sealed artifact byte bound");
    if (f_format(task.id, sizeof(task.id), "task-%04" PRId64, sequence) || (*definition->id && f_copy(task.id, sizeof(task.id), definition->id))) return f_say_failed(&pool->by);
    if (!open_expansion(pool, &expansion) || !place_task(pool, definition, task.id, sequence, expansion, bytes)) return false;
    if (!expansion_path(pool, expansion, path) || !add_line(pool->directory, "order", task.id) || !add_line(path, "tasks", task.id) ||
        !f_record_put_number(pool->directory, "task-count", sequence) || !f_record_put_number(pool->directory, "artifact-bytes", used + bytes) ||
        !pool_event(pool, &task, "task.added", "kind=%s expansion=%" PRId64, definition->kind, expansion)) return f_say_failed(&pool->by);
    return !f_copy(id, F_RECORD_NAME, task.id);
}

static bool in_expansion(const struct pool_task *task, int64_t number) { return f_record_number(task->directory, "expansion") == number; }
static bool write_membership(const struct pool *pool, const char *directory, int64_t number, size_t *tasks, char digest[72]) {
    struct hydra_text text = {0}, names = {0}; int64_t bytes = 0; char *list;
    *tasks = 0;
    for (size_t i = 0; i < pool->count; i++) {
        if (!in_expansion(&pool->tasks[i], number)) continue;
        bytes += f_record_number(pool->tasks[i].directory, "bytes");
        hydra_text_format(&names, "%s\"%s\"", *tasks ? "," : "", pool->tasks[i].id); ++*tasks;
    }
    list = hydra_text_take(&names);
    if (!list) return false;
    hydra_text_format(&text, "{\"schema_version\":1,\"pool\":\"%s\",\"expansion\":%" PRId64 ",\"sealed_at\":%lld,\"task_count\":%zu,\"artifact_bytes\":%" PRId64 ",\"tasks\":[%s]}\n",
        pool->name, number, (long long)time(NULL), *tasks, bytes, list);
    free(list);
    return save(directory, "manifest.json", &text) && f_record_digest(directory, "manifest.json", digest) && f_record_put(directory, "manifest-digest", digest) && f_record_put(directory, "state", "sealed");
}
bool pool_seal(struct pool *pool, int64_t *expansion) {
    int64_t number = f_record_number(pool->directory, "expansion-open"); size_t tasks; char path[F_PATH], digest[72];
    if (!number) return f_say_no(&pool->by, "nothing_to_seal", "run hydra pool add", "no open expansion; add tasks first");
    if (!pool_load(pool)) return false;
    if (!expansion_path(pool, number, path) || !write_membership(pool, path, number, &tasks, digest) || !f_record_put(pool->directory, "expansion-open", "")) return f_say_failed(&pool->by);
    for (size_t i = 0; i < pool->count; i++) {
        struct pool_task *task = &pool->tasks[i];
        if (task->state != POOL_PENDING || !in_expansion(task, number)) continue;
        if (!f_record_put(task->directory, "state", "ready") || !pool_event(pool, task, "task.ready", "expansion=%" PRId64, number)) return f_say_failed(&pool->by);
        task->state = POOL_READY;
    }
    *expansion = number;
    return pool_event(pool, NULL, "expansion.sealed", "expansion=%" PRId64 " tasks=%zu digest=%s", number, tasks, digest) ? true : f_say_failed(&pool->by);
}

/* A task that waits is cancelled now. One that runs is asked to stop and ends
 * when its worker reports, or when its claim is found stale. */
static bool ask_to_stop(struct pool *pool, struct pool_task *task) {
    static const char *const active[] = {"running", "waiting-approval", "waiting-remote", "queued"};
    char run[64], path[F_PATH], *answer = NULL; const char *const cancel[] = {"workflow", "cancel", run, NULL}; bool running = false;
    if (!f_record_has(task->directory, "cancel-requested") && !f_record_put_number(task->directory, "cancel-requested", (int64_t)time(NULL))) return f_say_failed(&pool->by);
    if (!pool_event(pool, task, "task.cancel_requested", "attempt=%" PRId64, f_record_number(task->directory, "attempts"))) return f_say_failed(&pool->by);
    pool_run_of(task, run);
    if (!*run || f_format(path, sizeof(path), "%s/workflows/runs/%s", pool->by.records, run)) return true;
    for (size_t i = 0; i < sizeof(active) / sizeof(active[0]); i++) running = running || f_record_is(path, "state", active[i]);
    if (running) {
        bool quiet = pool->by.quiet;
        pool->by.quiet = true;
        /* The worker sees cancel-requested in any case. */
        if (!f_caller_hydra(&pool->by, cancel, &answer)) answer = NULL;
        pool->by.quiet = quiet;
        free(answer);
    }
    return true;
}
bool pool_cancel_task(struct pool *pool, struct pool_task *task, const char **result) {
    bool unknown = task->state == POOL_RECOVERY;
    *result = "terminal";
    if (task->state == POOL_CLAIMED) { *result = "signalled"; return ask_to_stop(pool, task); }
    if (!unknown && task->state != POOL_PENDING && task->state != POOL_READY) return true;
    if (!unknown && !f_record_put_number(task->directory, "cancel-requested", (int64_t)time(NULL))) return f_say_failed(&pool->by);
    if (!f_record_put(task->directory, "state", "cancelled") || !pool_event(pool, task, "task.cancelled", "%s", unknown ? "operator unknown_outcome_abandoned" : "request")) return f_say_failed(&pool->by);
    task->state = POOL_CANCELLED; *result = "cancelled";
    return true;
}
bool pool_cancel(struct pool *pool, size_t *cancelled, size_t *signalled) {
    *cancelled = *signalled = 0;
    if ((!f_record_has(pool->directory, "cancel-requested") && !f_record_put_number(pool->directory, "cancel-requested", (int64_t)time(NULL))) ||
        !f_record_put(pool->directory, "state", "cancelled") || !f_record_put(pool->directory, "expansion-open", "") || !pool_event(pool, NULL, "pool.cancel_requested", "%s", "")) return f_say_failed(&pool->by);
    for (size_t i = 0; i < pool->count; i++) {
        const char *result;
        if (!pool_cancel_task(pool, &pool->tasks[i], &result)) return false;
        *cancelled += *result == 'c'; *signalled += *result == 's';
    }
    return true;
}
