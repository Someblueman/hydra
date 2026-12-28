#include "fleet/pool/pool.h"
#include "fleet/state/heads.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HELP "run hydra pool --help"

static void help(void) {
    fputs("Usage: hydra pool create <pool> [--max-tasks N] [--max-outstanding N] [--max-expansions N]\n"
        "                         [--max-artifact-bytes N] [--max-repair-rounds N] [--lease SECONDS] [--retry N]\n"
        "       hydra pool add <pool> --workflow <id|path> [--id <task>] [--idempotent] [--retry N] [--seal]\n"
        "       hydra pool add <pool> --exec <head> [--id <task>] [--idempotent] [--retry N] [--seal] -- <argv...>\n"
        "       hydra pool seal <pool>\n"
        "       hydra pool claim <pool> --worker <id> [--owner-pid <pid>] [--lease SECONDS]\n"
        "       hydra pool complete <pool> <task> --token <token> --outcome succeeded|failed [--run <run-id>]\n"
        "       hydra pool complete <pool> <task> --by <label> --outcome succeeded|failed|retry\n"
        "       hydra pool cancel <pool> [<task>]\n"
        "       hydra pool status <pool>\n"
        "       hydra pool list\n"
        "       hydra pool run <pool> [--worker <id>] [--max N] [--lease SECONDS]\n"
        "\n"
        "Every form accepts --json. Bounds are sealed when the pool is created. Tasks\n"
        "join the open expansion and become claimable only after `seal` freezes its\n"
        "membership. Claimed tasks run through `hydra workflow run` or `hydra exec`;\n"
        "`run` is a worker loop around those commands. A stale claim is reconciled\n"
        "from recorded evidence, never replayed: a non-idempotent task with an\n"
        "unknown outcome waits for `complete --by <label>`.\n", stdout);
}

/* An option of a command: a text, a number between least and most, or a flag
 * that is there or not. */
struct option { const char *name; const char **text; int64_t *number; bool *flag; int64_t least, most; };
static bool number_read(const char *text, int64_t least, int64_t most, int64_t *number) {
    if (!*text || strlen(text) > 18 || strspn(text, "0123456789") != strlen(text)) return false;
    *number = strtoll(text, NULL, 10);
    return *number >= least && *number <= most;
}
static bool option_value(const struct pool *pool, const struct option *option, const char *value) {
    if (option->text) { *option->text = value; return *value ? true : pool_refuse(pool, "invalid_input", HELP, "%s requires a value", option->name); }
    if (number_read(value, option->least, option->most, option->number)) return true;
    return pool_refuse(pool, "invalid_input", HELP, "%s must be an integer between %" PRId64 " and %" PRId64, option->name, option->least, option->most);
}
/* Reads the options up to the end or "--"; *used is how many words that was.
 * options ends with one that has no name. */
static bool options_read(const struct pool *pool, const struct option *options, int argc, char **argv, int *used) {
    int at = 0;
    while (at < argc && strcmp(argv[at], "--")) {
        const struct option *option = options;
        while (option->name && strcmp(option->name, argv[at])) option++;
        if (!option->name) return pool_refuse(pool, "invalid_input", HELP, "unknown option '%s'", argv[at]);
        if (option->flag) { *option->flag = true; at++; continue; }
        if (!option_value(pool, option, at + 1 < argc ? argv[at + 1] : "")) return false;
        at += 2;
    }
    *used = at;
    return true;
}
/* The same for a command that takes no words after "--". */
static bool only_options(const struct pool *pool, const struct option *options, int argc, char **argv) {
    int used = 0;
    return options_read(pool, options, argc, argv, &used) && (used == argc || pool_refuse(pool, "invalid_input", HELP, "unknown option '%s'", argv[used]));
}
static void begin(const char *command) { printf("{\"schema_version\":1,\"ok\":true,\"command\":\"pool %s\",\"data\":", command); }

static int create(struct pool *pool, int argc, char **argv) {
    int64_t bounds[POOL_BOUNDS]; struct option options[POOL_BOUNDS + 1] = {{0}}; char digest[72];
    for (size_t i = 0; i < POOL_BOUNDS; i++) {
        const struct pool_bound_rule *rule = &pool_bound_rules[i];
        bounds[i] = rule->usual;
        options[i] = (struct option){.name = rule->option, .number = &bounds[i], .least = rule->least, .most = rule->most};
    }
    if (!argc || !*argv[0]) return pool_refuse(pool, "invalid_input", HELP, "pool name is required") ? 0 : 1;
    if (!only_options(pool, options, argc - 1, argv + 1) || !pool_create(pool, argv[0], bounds) || !pool_load(pool)) return 1;
    if (pool->json) { begin("create"); pool_print_status(pool); puts("}"); return 0; }
    f_record_copy(pool->directory, "manifest-digest", digest, sizeof(digest));
    printf("Created pool %s (manifest %s)\n", pool->name, digest);
    return 0;
}

/* The shell still finds workflow files and checks that they are trusted. */
static char *workflow_file(const struct pool *pool, const char *name) {
    const char *const ask[] = {"adapter", "workflow-path", name, NULL}; char *answer = NULL;
    if (!pool_hydra(pool, ask, &answer)) return NULL;
    answer[strcspn(answer, "\n")] = '\0';
    return answer;
}
static bool definition_fits(const struct pool *pool, const char *workflow, const char *head, struct pool_definition *definition) {
    struct f_head found;
    if (*definition->id && !pool_name_valid(definition->id))
        return pool_refuse(pool, "invalid_input", "use lowercase letters, digits, single hyphens or underscores", "invalid task ID '%s'", definition->id);
    if (!workflow == !head) return pool_refuse(pool, "invalid_input", HELP, "one of --workflow or --exec is required");
    if (workflow && definition->argc) return pool_refuse(pool, "invalid_input", "use --exec <head> -- <argv...> for commands", "--workflow takes no argv");
    if (head && !definition->argc) return pool_refuse(pool, "invalid_input", HELP, "--exec requires a command argv after --");
    if (head && !f_head_of_branch(head, &found)) return pool_refuse(pool, "head_not_found", "spawn it first", "head '%s' has no durable state", head);
    if (definition->retry && !definition->idempotent) return pool_refuse(pool, "invalid_input", "only idempotent tasks may retry", "--retry requires --idempotent");
    definition->kind = workflow ? "workflow" : "exec"; definition->text = head;
    return true;
}
static bool add_locked(struct pool *pool, const struct pool_definition *definition, bool seal, char id[POOL_NAME], int64_t *sealed) {
    bool done;
    if (!pool_lock(pool)) return false;
    done = pool_add(pool, definition, id) && (!seal || pool_seal(pool, sealed)) && pool_load(pool);
    pool_unlock(pool);
    return done;
}
static void show_added(const struct pool *pool, const struct pool_task *task, int64_t sealed) {
    int64_t expansion = f_record_number(task->directory, "expansion"); const char *state = pool_state_names[task->state];
    if (!pool->json) { printf("Added %s to pool %s (expansion %" PRId64 ", %s)\n", task->id, pool->name, expansion, state); return; }
    begin("add");
    printf("{\"pool\":\"%s\",\"task_id\":\"%s\",\"state\":\"%s\",\"expansion\":%" PRId64 ",\"sealed_expansion\":", pool->name, task->id, state, expansion);
    if (sealed) printf("%" PRId64 "}}\n", sealed); else puts("null}}");
}
static int add(struct pool *pool, int argc, char **argv) {
    const char *workflow = NULL, *head = NULL; char *file = NULL, id[POOL_NAME]; bool seal = false, done; int used = 0; int64_t sealed = 0;
    struct pool_definition definition = {.id = "", .retry = f_record_number(pool->directory, "retry")};
    const struct option options[] = {{.name = "--workflow", .text = &workflow}, {.name = "--exec", .text = &head}, {.name = "--id", .text = &definition.id},
        {.name = "--idempotent", .flag = &definition.idempotent}, {.name = "--retry", .number = &definition.retry, .most = 10}, {.name = "--seal", .flag = &seal}, {0}};
    if (!options_read(pool, options, argc, argv, &used)) return 1;
    if (used < argc) { definition.argc = argc - used - 1; definition.argv = argv + used + 1; }
    if (!definition_fits(pool, workflow, head, &definition)) return 1;
    if (workflow && !(definition.text = file = workflow_file(pool, workflow))) return 1;
    done = add_locked(pool, &definition, seal, id, &sealed);
    free(file);
    if (done) show_added(pool, pool_task(pool, id), sealed);
    return done ? 0 : 1;
}

static int seal(struct pool *pool, int argc, char **argv) {
    char path[F_PATH], digest[72]; int64_t number = 0; size_t tasks = 0; bool done;
    (void)argc; (void)argv;
    if (!pool_lock(pool)) return 1;
    done = pool_seal(pool, &number);
    pool_unlock(pool);
    if (!done) return 1;
    if (f_format(path, sizeof(path), "%s/expansions/%" PRId64, pool->directory, number)) return 1;
    f_record_copy(path, "manifest-digest", digest, sizeof(digest));
    for (size_t i = 0; i < pool->count; i++) tasks += f_record_number(pool->tasks[i].directory, "expansion") == number;
    if (pool->json) { begin("seal"); printf("{\"pool\":\"%s\",\"expansion\":%" PRId64 ",\"task_count\":%zu,\"manifest_digest\":\"%s\"}}\n", pool->name, number, tasks, digest); }
    else printf("Sealed expansion %" PRId64 " of pool %s (%zu task(s), manifest %s)\n", number, pool->name, tasks, digest);
    return 0;
}

static void show_claim(const struct pool *pool, const struct pool_claim *claim) {
    if (!pool->json) {
        if (claim->task) printf("Claimed %s (token %s, lease %" PRId64 "s)\n", claim->task->id, claim->token, claim->lease);
        else printf("Nothing claimed: %s\n", claim->reason);
        return;
    }
    begin("claim");
    printf("{\"pool\":\"%s\",\"claimed\":%s,\"reason\":", pool->name, claim->task ? "true" : "false");
    f_print_json_or_null(claim->task ? "" : claim->reason); fputs(",\"token\":", stdout); f_print_json_or_null(claim->task ? claim->token : "");
    printf(",\"lease_seconds\":%" PRId64 ",\"reconciled\":%zu,\"task\":", claim->lease, claim->reconciled);
    if (claim->task) pool_print_task(claim->task); else fputs("null", stdout);
    puts("}}");
}
static int claim(struct pool *pool, int argc, char **argv) {
    struct pool_claim claim = {.worker = NULL, .lease = f_record_number(pool->directory, "lease-seconds")}; bool done;
    const struct option options[] = {{.name = "--worker", .text = &claim.worker}, {.name = "--owner-pid", .number = &claim.owner, .least = 1, .most = 4194304},
        {.name = "--lease", .number = &claim.lease, .least = 1, .most = 86400}, {0}};
    if (!only_options(pool, options, argc, argv)) return 1;
    if (!claim.worker) return pool_refuse(pool, "invalid_input", "name the worker that will execute the task", "--worker is required") ? 0 : 1;
    if (strspn(claim.worker, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._@:-") != strlen(claim.worker))
        return pool_refuse(pool, "invalid_input", "choose a plain label", "worker labels use letters, digits, '.', '_', '@', ':' and '-'") ? 0 : 1;
    if (!pool_lock(pool)) return 1;
    done = pool_load(pool) && pool_claim(pool, &claim);
    pool_unlock(pool);
    if (done) show_claim(pool, &claim);
    return done ? 0 : 1;
}

static struct pool_task *task_named(const struct pool *pool, const char *id) {
    char recovery[128]; struct pool_task *task = pool_task(pool, id);
    if (!task && !f_format(recovery, sizeof(recovery), "inspect with hydra pool status %s", pool->name))
        (void)pool_refuse(pool, "not_found", recovery, "task '%s' does not exist in pool '%s'", id, pool->name);
    return task;
}
struct ending { const char *token, *by, *outcome, *run; };
static bool end_task(struct pool *pool, struct pool_task *task, const struct ending *ending) {
    bool plain = !strcmp(ending->outcome, "succeeded") || !strcmp(ending->outcome, "failed");
    if (*ending->token) return plain ? pool_complete(pool, task, ending->token, ending->outcome, ending->run) : pool_refuse(pool, "invalid_input", HELP, "--outcome must be succeeded or failed");
    if (!*ending->by) return pool_refuse(pool, "invalid_input", HELP, "complete requires --token (worker) or --by (operator decision)");
    if (!plain && strcmp(ending->outcome, "retry")) return pool_refuse(pool, "invalid_input", HELP, "--outcome must be succeeded, failed or retry");
    return pool_resolve(pool, task, ending->outcome, ending->by);
}
static int complete(struct pool *pool, int argc, char **argv) {
    struct ending ending = {"", "", "", ""}; struct pool_task *task = NULL; bool done;
    const struct option options[] = {{.name = "--token", .text = &ending.token}, {.name = "--by", .text = &ending.by}, {.name = "--outcome", .text = &ending.outcome}, {.name = "--run", .text = &ending.run}, {0}};
    if (argc && !only_options(pool, options, argc - 1, argv + 1)) return 1;
    if (*ending.run && !f_valid_id(ending.run, "run_")) return pool_refuse(pool, "invalid_input", "copy the ID printed by hydra workflow run", "--run requires a workflow run ID") ? 0 : 1;
    if (!pool_lock(pool)) return 1;
    done = pool_load(pool) && (task = task_named(pool, argc ? argv[0] : "")) && end_task(pool, task, &ending);
    pool_unlock(pool);
    if (!done) return 1;
    if (pool->json) { begin("complete"); printf("{\"pool\":\"%s\",\"task_id\":\"%s\",\"outcome\":\"%s\",\"state\":\"%s\"}}\n", pool->name, task->id, ending.outcome, pool_state_names[task->state]); }
    else printf("Task %s: %s\n", task->id, pool_state_names[task->state]);
    return 0;
}

static void show_cancelled(const struct pool *pool, const struct pool_task *task, const char *result) {
    const char *state = pool_state_names[task->state];
    if (!pool->json) { printf("Task %s: %s (%s)\n", task->id, state, result); return; }
    begin("cancel"); printf("{\"pool\":\"%s\",\"task_id\":\"%s\",\"result\":\"%s\",\"state\":\"%s\"}}\n", pool->name, task->id, result, state);
}
static int cancel(struct pool *pool, int argc, char **argv) {
    struct pool_task *task = NULL; size_t cancelled = 0, signalled = 0; const char *result = ""; bool one = argc && *argv[0], done;
    if (!pool_lock(pool)) return 1;
    done = pool_load(pool) && (one ? (task = task_named(pool, argv[0])) && pool_cancel_task(pool, task, &result) : pool_cancel(pool, &cancelled, &signalled));
    pool_unlock(pool);
    if (!done) return 1;
    if (one) show_cancelled(pool, task, result);
    else if (pool->json) { begin("cancel"); printf("{\"pool\":\"%s\",\"task_id\":null,\"cancelled\":%zu,\"signalled\":%zu,\"state\":\"cancelled\"}}\n", pool->name, cancelled, signalled); }
    else printf("Pool %s: cancelled (%zu queued task(s) cancelled, %zu claimed task(s) asked to stop)\n", pool->name, cancelled, signalled);
    return 0;
}

static int status(struct pool *pool, int argc, char **argv) {
    (void)argc; (void)argv;
    if (!pool_load(pool)) return 1;
    if (pool->json) { begin("status"); pool_print_status(pool); puts("}"); } else pool_show_status(pool);
    return 0;
}
static int run(struct pool *pool, int argc, char **argv) {
    char host[256], label[300]; const char *worker = label; int64_t most = 0, lease = f_record_number(pool->directory, "lease-seconds");
    const struct option options[] = {{.name = "--worker", .text = &worker}, {.name = "--max", .number = &most, .least = 1, .most = 1024}, {.name = "--lease", .number = &lease, .least = 1, .most = 86400}, {0}};
    if (gethostname(host, sizeof(host)) && f_copy(host, sizeof(host), "host")) return 1;
    host[sizeof(host) - 1] = '\0';
    if (f_format(label, sizeof(label), "%s-%ld", host, (long)getpid()) || !only_options(pool, options, argc, argv)) return 1;
    return pool_work(pool, worker, most, lease);
}
static int list(struct pool *pool, int argc, char **argv) { (void)argc; (void)argv; return pool_list(pool); }

/* Takes --json out of the words before "--"; what follows is a task's own. */
static bool take_json(int *argc, char **argv) {
    int kept = 0, at = 0; bool json = false;
    for (; at < *argc && strcmp(argv[at], "--"); at++) {
        if (!strcmp(argv[at], "--json") || !strcmp(argv[at], "-j")) json = true;
        else argv[kept++] = argv[at];
    }
    while (at < *argc) argv[kept++] = argv[at++];
    *argc = kept;
    return json;
}
int pool_command(int argc, char **argv) {
    /* own: the command names no pool that exists. */
    static const struct { const char *name; int (*run)(struct pool *pool, int argc, char **argv); bool own; } commands[] = {
        {"create", create, true}, {"list", list, true}, {"add", add, false}, {"seal", seal, false}, {"claim", claim, false},
        {"complete", complete, false}, {"cancel", cancel, false}, {"status", status, false}, {"run", run, false}};
    struct pool pool = {.json = take_json(&argc, argv)}; size_t at = 0; int skip, result = 1;
    if (!argc || !strcmp(argv[0], "--help") || !strcmp(argv[0], "-h")) { help(); return argc ? 0 : 1; }
    while (at < sizeof(commands) / sizeof(commands[0]) && strcmp(argv[0], commands[at].name)) at++;
    if (at == sizeof(commands) / sizeof(commands[0])) return pool_refuse(&pool, "invalid_input", HELP, "unknown pool command '%s'", argv[0]) ? 0 : 1;
    skip = commands[at].own || argc < 2 ? 1 : 2;
    if (pool_project(&pool) && (commands[at].own || pool_find(&pool, argc > 1 ? argv[1] : ""))) result = commands[at].run(&pool, argc - skip, argv + skip);
    pool_close(&pool);
    return result;
}
