#include "fleet/pool/pool.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static const char *truth(bool value) { return value ? "true" : "false"; }
static void print_field(const char *directory, const char *name) {
    char *value = f_record_text(directory, name);
    f_print_json(value ? value : "");
    free(value);
}
static void print_field_or_null(const char *directory, const char *name) {
    char *value = f_record_text(directory, name);
    f_print_json_or_null(value ? value : "");
    free(value);
}

static void print_argv(const struct pool_task *task) {
    char path[F_PATH], *lines = f_path(path, sizeof(path), task->directory, "argv") ? NULL : f_read(path, 2U * 1024U * 1024U), *next;
    for (char *line = lines; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        if (line != lines) putchar(',');
        f_print_json(line);
    }
    free(lines);
}
static void print_claim(const struct pool_task *task) {
    char claim[F_PATH];
    if (!f_record_has(task->directory, "claim") || f_path(claim, sizeof(claim), task->directory, "claim")) { fputs("null", stdout); return; }
    fputs("{\"worker\":", stdout); print_field(claim, "worker");
    fputs(",\"host\":", stdout); print_field(claim, "host");
    fputs(",\"pid\":", stdout); print_field_or_null(claim, "pid");
    printf(",\"claimed_at\":%" PRId64 ",\"expires_at\":%" PRId64 ",\"stale\":%s}", f_record_number(claim, "created_at"), f_record_number(claim, "expires-at"), truth(pool_claim_stale(task)));
}
void pool_print_task(const struct pool_task *task) {
    char attempt[F_PATH], run[64], kind[16]; const char *directory = task->directory;
    f_record_copy(directory, "kind", kind, sizeof(kind));
    printf("{\"task_id\":\"%s\",\"state\":\"%s\",\"kind\":\"%s\",\"definition\":", task->id, pool_state_names[task->state], kind);
    print_field(directory, "definition"); fputs(",\"argv\":[", stdout); print_argv(task);
    printf("],\"idempotent\":%s,\"retry\":%" PRId64 ",\"attempts\":%" PRId64 ",\"expansion\":%" PRId64 ",\"cancel_requested\":%s,\"claim\":",
        truth(f_record_is(directory, "idempotent", "true")), f_record_number(directory, "retry"), f_record_number(directory, "attempts"),
        f_record_number(directory, "expansion"), truth(f_record_has(directory, "cancel-requested")));
    print_claim(task);
    pool_run_of(task, run);
    fputs(",\"run_id\":", stdout); f_print_json_or_null(run);
    if (!pool_attempt(task, attempt)) *attempt = '\0';
    fputs(",\"last_outcome\":", stdout); print_field_or_null(attempt, "outcome");
    fputs(",\"outcome_source\":", stdout); print_field_or_null(attempt, "source");
    putchar('}');
}

static size_t members(const struct pool *pool, int64_t expansion) {
    size_t count = 0;
    for (size_t i = 0; i < pool->count; i++) count += f_record_number(pool->tasks[i].directory, "expansion") == expansion;
    return count;
}
static void print_expansions(const struct pool *pool) {
    char path[F_PATH];
    for (int64_t number = 1; !f_format(path, sizeof(path), "%s/expansions/%" PRId64, pool->directory, number) && f_present(path) == F_FOUND; number++) {
        char state[16];
        f_record_copy(path, "state", state, sizeof(state));
        printf("%s{\"number\":%" PRId64 ",\"state\":\"%s\",\"task_count\":%zu,\"manifest_digest\":", number > 1 ? "," : "", number, state, members(pool, number));
        print_field_or_null(path, "manifest-digest"); putchar('}');
    }
}
static void print_usage(const struct pool *pool, int64_t open) {
    const char *directory = pool->directory;
    printf("},\"usage\":{\"tasks\":%" PRId64 ",\"expansions\":%" PRId64 ",\"open_expansion\":", f_record_number(directory, "task-count"), f_record_number(directory, "expansion-count"));
    if (open) printf("%" PRId64, open); else fputs("null", stdout);
    printf(",\"artifact_bytes\":%" PRId64 ",\"repair_rounds\":%" PRId64 ",\"outstanding\":%zu},\"counts\":{", f_record_number(directory, "artifact-bytes"),
        f_record_number(directory, "repair-rounds"), pool_count(pool, POOL_CLAIMED));
    for (int state = 0; state < POOL_STATES; state++)
        printf("%s\"%s\":%zu", state ? "," : "", state == POOL_RECOVERY ? "recovery_required" : pool_state_names[state], pool_count(pool, (enum pool_state)state));
}
void pool_print_status(const struct pool *pool) {
    const char *directory = pool->directory; char state[16]; int64_t open = f_record_number(directory, "expansion-open");
    bool drained = !open && !pool_count(pool, POOL_PENDING) && !pool_count(pool, POOL_READY) && !pool_count(pool, POOL_CLAIMED);
    f_record_copy(directory, "state", state, sizeof(state));
    printf("{\"pool\":\"%s\",\"state\":\"%s\",\"created_at\":%" PRId64 ",\"manifest_digest\":", pool->name, state, f_record_number(directory, "created-at"));
    print_field(directory, "manifest-digest"); fputs(",\"bounds\":{", stdout);
    for (size_t i = 0; i < POOL_BOUNDS; i++) printf("%s\"%s\":%" PRId64, i ? "," : "", pool_bound_rules[i].key, f_record_number(directory, pool_bound_rules[i].file));
    print_usage(pool, open);
    printf("},\"drained\":%s,\"cancel_requested\":%s,\"expansions\":[", truth(drained), truth(f_record_has(directory, "cancel-requested")));
    print_expansions(pool); fputs("],\"tasks\":[", stdout);
    for (size_t i = 0; i < pool->count; i++) { if (i) putchar(','); pool_print_task(&pool->tasks[i]); }
    fputs("]}", stdout);
}

static void show_task(const struct pool_task *task) {
    char kind[16], claim[F_PATH];
    f_record_copy(task->directory, "kind", kind, sizeof(kind));
    printf("  %s [%s]: %s (attempts=%" PRId64 ", expansion=%" PRId64 ")", task->id, kind, pool_state_names[task->state], f_record_number(task->directory, "attempts"), f_record_number(task->directory, "expansion"));
    if (f_record_has(task->directory, "claim") && !f_path(claim, sizeof(claim), task->directory, "claim")) {
        char *worker = f_record_text(claim, "worker");
        printf(" worker=%s%s", worker ? worker : "", pool_claim_stale(task) ? " stale" : "");
        free(worker);
    }
    puts(f_record_has(task->directory, "cancel-requested") ? " cancel-requested" : "");
}
void pool_show_status(const struct pool *pool) {
    const char *directory = pool->directory; char state[16]; int64_t open = f_record_number(directory, "expansion-open");
    f_record_copy(directory, "state", state, sizeof(state));
    printf("Pool %s: %s (tasks %" PRId64 "/%" PRId64 ", expansions %" PRId64 "/%" PRId64 ", outstanding %zu/%" PRId64 ", repair rounds %" PRId64 "/%" PRId64 ")\n", pool->name, state,
        f_record_number(directory, "task-count"), f_record_number(directory, "max-tasks"), f_record_number(directory, "expansion-count"), f_record_number(directory, "max-expansions"),
        pool_count(pool, POOL_CLAIMED), f_record_number(directory, "max-outstanding"), f_record_number(directory, "repair-rounds"), f_record_number(directory, "max-repair-rounds"));
    if (open) printf("  expansion %" PRId64 " is open; seal it before its tasks can be claimed\n", open);
    for (size_t i = 0; i < pool->count; i++) show_task(&pool->tasks[i]);
}

static int only_pools(const struct dirent *entry) { return f_record_name(entry->d_name); }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
static void list_one(const struct pool *pool, bool first) {
    char state[16]; int64_t tasks = f_record_number(pool->directory, "task-count");
    size_t claimed = pool_count(pool, POOL_CLAIMED), ready = pool_count(pool, POOL_READY), recovery = pool_count(pool, POOL_RECOVERY);
    f_record_copy(pool->directory, "state", state, sizeof(state));
    if (pool->by.json) printf("%s{\"pool\":\"%s\",\"state\":\"%s\",\"tasks\":%" PRId64 ",\"claimed\":%zu,\"ready\":%zu,\"recovery_required\":%zu}", first ? "" : ",", pool->name, state, tasks, claimed, ready, recovery);
    else printf("%s\t%s\ttasks=%" PRId64 "\tclaimed=%zu\tready=%zu\trecovery-required=%zu\n", pool->name, state, tasks, claimed, ready, recovery);
}
/* A pool that cannot be read is named on standard error; the others are
 * listed all the same. */
int pool_list(struct pool *pool) {
    struct dirent **entries = NULL; int count = scandir(pool->root, &entries, only_pools, by_name), status = 0; bool first = true;
    if (pool->by.json) fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"pool list\",\"data\":{\"pools\":[", stdout);
    for (int i = 0; i < count; i++) {
        const char *name = entries[i]->d_name;
        if (!f_copy(pool->name, sizeof(pool->name), name) && !f_path(pool->directory, F_PATH, pool->root, name) && f_record_has(pool->directory, "pool-id")) {
            pool->by.quiet = true;
            if (pool_load(pool)) { list_one(pool, first); first = false; }
            else { fprintf(stderr, "Error: pool '%s' has a damaged record; see hydra pool status %s\n", name, name); status = 1; }
        }
        free(entries[i]);
    }
    free(entries);
    if (pool->by.json) puts("]}}"); else if (first && !status) puts("No pools");
    return status;
}
