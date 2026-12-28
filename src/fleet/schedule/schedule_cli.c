#include "fleet/schedule/schedule.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HELP "run hydra schedule --help"

static void help(void) {
    fputs("Usage: hydra schedule add <name> --every <N>m|<N>h|<N>d --workflow <id|path>\n"
        "                           [--missed skip|catch-up] [--catch-up-limit N] [--reboot-recovery] [--install]\n"
        "       hydra schedule add <name> --every <N>m|<N>h|<N>d --pool <pool> [--workflow <id|path>] [...]\n"
        "       hydra schedule add <name> --every <N>m|<N>h|<N>d --wake <wake>   (see hydra wake --help)\n"
        "       hydra schedule install <name> [--format crontab|systemd|launchd]\n"
        "       hydra schedule uninstall <name>\n"
        "       hydra schedule list\n"
        "       hydra schedule remove <name>\n"
        "       hydra schedule run-now <name> [--token <token>]\n"
        "       hydra schedule status <name> [--format crontab|systemd|launchd|all]\n"
        "\n", stdout);
    fputs("Every form accepts --json. `add` and `status` print the exact host-timer entry\n"
        "(crontab line, systemd timer/service units, launchd plist). `install`, or `add\n"
        "--install`, puts it in place for you, and `uninstall` or `remove` takes it away;\n"
        "Hydra has no daemon of its own. Each firing runs `hydra schedule run-now`, whose\n"
        "dedup token is the current slot (floor(now / interval)), so a double timer fire\n"
        "and a run-now in the same slot submit once. `--workflow` runs the workflow in\n"
        "the firing process (the execution owner); `--pool P --workflow W` only adds a\n"
        "sealed task to the pool; `--pool P` alone runs the pool worker loop.\n"
        "Missed slots are skipped (default) or caught up, bounded by --catch-up-limit.\n"
        "--reboot-recovery opts into @reboot / Persistent=true / RunAtLoad entries.\n", stdout);
}

static bool name_taken(struct schedule *schedule, const char *name) {
    return f_record_name(name) && !f_copy(schedule->name, sizeof(schedule->name), name) && !f_path(schedule->directory, F_PATH, schedule->root, name);
}
static bool bad_name(const struct schedule *schedule, const char *name) {
    return f_say_no(&schedule->by, "invalid_input", "use lowercase letters, digits, single hyphens or underscores", "invalid schedule name '%s'", name);
}
bool schedule_find(struct schedule *schedule, const char *name) {
    char recovery[128];
    if (!name_taken(schedule, name)) return bad_name(schedule, name);
    if (f_present(schedule->directory) == F_FOUND) return true;
    return !f_format(recovery, sizeof(recovery), "create it with hydra schedule add %s", name) && f_say_no(&schedule->by, "not_found", recovery, "schedule '%s' does not exist", name);
}
bool schedule_lock(const struct schedule *schedule) {
    return f_caller_lock(&schedule->by, "schedule", schedule->name) || f_say_no(&schedule->by, "busy", "retry when it finishes", "schedule '%s' is being fired or changed by another process", schedule->name);
}
void schedule_unlock(const struct schedule *schedule) { f_caller_unlock(&schedule->by, "schedule", schedule->name); }
bool schedule_event(const struct schedule *schedule, const char *type, const char *format, ...) {
    struct hydra_text text = {0}; char *detail, subject[F_RECORD_NAME + 16]; va_list values; bool done;
    va_start(values, format);
    hydra_text_values(&text, format, values);
    va_end(values);
    detail = hydra_text_take(&text);
    done = detail && !f_format(subject, sizeof(subject), "\"schedule\":\"%s\"", schedule->name) && f_record_log(schedule->directory, subject, type, detail);
    free(detail);
    return done;
}

/* What `add` was asked for. */
struct wanted { const char *every, *workflow, *pool, *wake, *policy, *format, *kind; int64_t limit; bool reboot, install; struct cadence cadence; };
static bool write_manifest(const struct schedule *schedule, const char *directory, const struct wanted *wanted, int64_t now) {
    struct hydra_text text = {0}; char path[F_PATH], digest[72], *bytes; bool done;
    hydra_text_format(&text, "{\"schema_version\":1,\"schedule\":\"%s\",\"project_id\":\"%s\",\"created_at\":%" PRId64 ",\"every\":\"%s\",\"interval_seconds\":%" PRId64 ",\"submission\":{\"kind\":\"%s\",\"workflow\":",
        schedule->name, schedule->by.project, now, wanted->every, wanted->cadence.seconds, wanted->kind);
    if (wanted->workflow) f_add_json(&text, wanted->workflow); else hydra_text_add(&text, "null");
    hydra_text_add(&text, ",\"pool\":");
    if (wanted->pool) f_add_json(&text, wanted->pool); else hydra_text_add(&text, "null");
    if (*wanted->wake) hydra_text_format(&text, ",\"wake\":\"%s\"", wanted->wake);
    hydra_text_format(&text, "},\"missed_policy\":\"%s\",\"catch_up_limit\":%" PRId64 ",\"reboot_recovery\":%s}\n", wanted->policy, wanted->limit, wanted->reboot ? "true" : "false");
    bytes = hydra_text_take(&text);
    done = bytes && !f_path(path, sizeof(path), directory, "manifest.json") && !f_write(path, bytes, strlen(bytes), true) &&
        f_record_digest(directory, "manifest.json", digest) && f_record_put(directory, "manifest-digest", digest);
    free(bytes);
    return done;
}
static bool write_schedule(const struct schedule *schedule, const char *directory, const struct wanted *wanted) {
    int64_t now = (int64_t)time(NULL); bool done;
    const struct { const char *name, *value; } values[] = {{"schema-version", "1"}, {"schedule-id", schedule->name}, {"project-id", schedule->by.project}, {"state", "enabled"},
        {"every", wanted->every}, {"kind", wanted->kind}, {"workflow", wanted->workflow ? wanted->workflow : "-"}, {"pool", wanted->pool ? wanted->pool : "-"}, {"wake", wanted->wake},
        {"missed-policy", wanted->policy}, {"reboot-recovery", wanted->reboot ? "true" : "false"}, {"last-slot", ""}};
    done = f_record_make(directory, "firings") && f_record_put_number(directory, "created-at", now) && f_record_put_number(directory, "interval-seconds", wanted->cadence.seconds) &&
        f_record_put_number(directory, "catch-up-limit", wanted->limit) && f_record_put_number(directory, "missed-total", 0) && write_manifest(schedule, directory, wanted, now);
    for (size_t i = 0; done && i < sizeof(values) / sizeof(values[0]); i++) done = f_record_put(directory, values[i].name, values[i].value);
    return done;
}
/* The schedule appears whole or not at all, as pool_create does it. */
static bool create(struct schedule *schedule, const struct wanted *wanted) {
    char temporary[F_PATH];
    if (f_present(schedule->directory) != F_MISSING) return f_say_no(&schedule->by, "already_exists", "remove it first or choose another name", "schedule '%s' already exists", schedule->name);
    if (f_mkdirs(schedule->root) || f_path(temporary, sizeof(temporary), schedule->root, ".schedule.XXXXXX") || !mkdtemp(temporary)) return f_say_failed(&schedule->by);
    if (!write_schedule(schedule, temporary, wanted) || rename(temporary, schedule->directory)) { (void)f_remove_tree(temporary); return f_say_failed(&schedule->by); }
    return schedule_event(schedule, "schedule.created", "every=%s kind=%s", wanted->every, wanted->kind) && timer_keep_path(schedule) ? true : f_say_failed(&schedule->by);
}

static bool one_kind(const struct schedule *schedule, const char *format) {
    return strcmp(format, "all") || f_say_no(&schedule->by, "invalid_input", "name crontab, systemd or launchd", "one kind of timer can be installed, not all");
}
static bool pool_there(const struct schedule *schedule, const char *pool) {
    char path[F_PATH], recovery[128];
    if (f_record_name(pool) && !f_format(path, sizeof(path), "%s/pools/%s", schedule->by.records, pool) && f_present(path) == F_FOUND) return true;
    if (f_format(recovery, sizeof(recovery), "create it with hydra pool create %s", pool)) *recovery = '\0';
    return f_say_no(&schedule->by, "not_found", recovery, "pool '%s' does not exist", pool);
}
/* What a firing starts; NULL when nothing was named. */
static const char *kind_of(const struct wanted *wanted) {
    if (wanted->pool) return wanted->workflow ? "pool-add" : "pool-run";
    return wanted->workflow ? "workflow" : *wanted->wake ? "wake" : NULL;
}
static bool wanted_fits(const struct schedule *schedule, const char *name, struct wanted *wanted) {
    if (wanted->install && !one_kind(schedule, wanted->format)) return false;
    if (!f_record_name(name)) return bad_name(schedule, name);
    if (*wanted->wake && !f_record_name(wanted->wake)) return f_say_no(&schedule->by, "invalid_input", HELP, "--wake needs the name of a wake");
    if (!cadence_read(wanted->every, &wanted->cadence))
        return f_say_no(&schedule->by, "invalid_input", HELP, "--every must be a divisor of the hour (e.g. 15m), of the day (e.g. 6h) or 1-28 days (e.g. 1d)");
    if (!(wanted->kind = kind_of(wanted))) return f_say_no(&schedule->by, "invalid_input", HELP, "--workflow, --pool or --wake is required");
    return !wanted->pool || pool_there(schedule, wanted->pool);
}
static bool print_status(const struct schedule *schedule, const char *action) {
    f_say_data(&schedule->by, action); schedule_print_status(schedule); puts("}");
    return true;
}
static bool install_locked(const struct schedule *schedule, const char *format, const char *action) {
    const char *kind = strcmp(format, "default") ? format : timer_usual(); char every[16]; bool done;
    if (!schedule_lock(schedule)) return false;
    done = timer_install(schedule, kind);
    schedule_unlock(schedule);
    if (!done) return false;
    if (schedule->by.json) return print_status(schedule, action);
    f_record_copy(schedule->directory, "every", every, sizeof(every));
    printf("Schedule %s now runs every %s: its %s timer is installed.\n", schedule->name, every, kind);
    if (!strcmp(kind, "systemd")) puts("It stops when you log out, unless you run: loginctl enable-linger");
    return true;
}
static int add(struct schedule *schedule, int argc, char **argv) {
    static const char *const policies[] = {"skip", "catch-up", NULL}; const char *name = argc ? argv[0] : ""; char *file = NULL; bool done;
    struct wanted wanted = {.every = "", .wake = "", .policy = "skip", .format = "default", .limit = 4};
    const struct f_option options[] = {{.name = "--every", .text = &wanted.every}, {.name = "--workflow", .text = &wanted.workflow}, {.name = "--pool", .text = &wanted.pool}, {.name = "--wake", .text = &wanted.wake},
        {.name = "--missed", .text = &wanted.policy, .words = policies}, {.name = "--catch-up-limit", .number = &wanted.limit, .least = 1, .most = 16}, {.name = "--reboot-recovery", .flag = &wanted.reboot},
        {.name = "--install", .flag = &wanted.install}, {.name = "--format", .text = &wanted.format, .words = timer_formats}, {0}};
    if (!f_options(&schedule->by, options, argc ? argc - 1 : 0, argv + 1) || !wanted_fits(schedule, name, &wanted)) return 1;
    if (wanted.workflow && !(wanted.workflow = file = f_caller_workflow(&schedule->by, wanted.workflow))) return 1;
    done = name_taken(schedule, name) && create(schedule, &wanted);
    free(file);
    if (!done) return 1;
    if (wanted.install) return install_locked(schedule, wanted.format, "add") ? 0 : 1;
    if (schedule->by.json) return print_status(schedule, "add") ? 0 : 1;
    printf("Created schedule %s (every %s, %s). It needs a timer: run hydra schedule install %s, or install this yourself.\n", name, wanted.every, wanted.kind, name);
    return schedule_show_timers(schedule, wanted.format) ? 0 : 1;
}
static bool format_option(const struct schedule *schedule, int argc, char **argv, const char **format) {
    const struct f_option options[] = {{.name = "--format", .text = format, .words = timer_formats}, {0}};
    *format = "default";
    return f_options(&schedule->by, options, argc, argv);
}
static int install(struct schedule *schedule, int argc, char **argv) {
    const char *format;
    return format_option(schedule, argc, argv, &format) && one_kind(schedule, format) && install_locked(schedule, format, "install") ? 0 : 1;
}
static int status(struct schedule *schedule, int argc, char **argv) {
    const char *format;
    if (!format_option(schedule, argc, argv, &format)) return 1;
    return (schedule->by.json ? print_status(schedule, "status") : schedule_show_status(schedule, format)) ? 0 : 1;
}

/* Takes the timer away and, for remove, the schedule with it. */
static bool take_away(const struct schedule *schedule, bool whole, char format[16]) {
    bool done;
    if (!schedule_lock(schedule)) return false;
    f_record_copy(schedule->directory, "timer-installed", format, 16);
    done = timer_uninstall(schedule);
    if (done && whole && f_remove_tree(schedule->directory)) done = f_say_failed(&schedule->by);
    schedule_unlock(schedule);
    return done;
}
static int uninstall(struct schedule *schedule, int argc, char **argv) {
    char format[16];
    (void)argv;
    if (argc) return f_say_no(&schedule->by, "invalid_input", HELP, "uninstall takes one schedule") ? 0 : 1;
    if (!take_away(schedule, false, format)) return 1;
    if (schedule->by.json) (void)print_status(schedule, "uninstall");
    else if (*format) printf("Removed the %s timer of schedule %s.\n", format, schedule->name);
    else printf("Hydra installed no timer for schedule %s.\n", schedule->name);
    return 0;
}
static int remove_one(struct schedule *schedule, int argc, char **argv) {
    char format[16];
    (void)argc; (void)argv;
    if (!take_away(schedule, true, format)) return 1;
    if (schedule->by.json) { f_say_data(&schedule->by, "remove"); printf("{\"schedule\":\"%s\",\"removed\":true}}\n", schedule->name); }
    else if (*format) printf("Removed schedule %s and its %s timer.\n", schedule->name, format);
    else printf("Removed schedule %s. If you installed its timer yourself, remove that too: the entry (crontab -e, systemctl --user disable --now hydra-schedule-%s.timer, or launchctl unload).\n", schedule->name, schedule->name);
    return 0;
}
static int run_now(struct schedule *schedule, int argc, char **argv) {
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyz0123456789_-"; const char *token = NULL;
    const struct f_option options[] = {{.name = "--token", .text = &token}, {0}};
    if (!f_options(&schedule->by, options, argc, argv)) return 1;
    if (token && (strspn(token, allowed) != strlen(token) || *token == '-' || *token == '_'))
        return f_say_no(&schedule->by, "invalid_input", "use lowercase letters, digits, hyphens or underscores", "invalid token '%s'", token) ? 0 : 1;
    if (token && strlen(token) > 128) return f_say_no(&schedule->by, "invalid_input", "use a shorter token", "token is longer than 128 characters") ? 0 : 1;
    return schedule_fire(schedule, token);
}
static int list(struct schedule *schedule, int argc, char **argv) { (void)argc; (void)argv; return schedule_list(schedule); }

int schedule_command(int argc, char **argv) {
    /* own: the action names no schedule that exists. */
    static const struct { const char *name; int (*run)(struct schedule *schedule, int argc, char **argv); bool own; } actions[] = {
        {"add", add, true}, {"list", list, true}, {"install", install, false}, {"uninstall", uninstall, false}, {"remove", remove_one, false}, {"run-now", run_now, false}, {"status", status, false}};
    struct schedule schedule = {.by = {.command = "schedule"}}; size_t at = 0; int skip; const char *name;
    f_caller_json(&schedule.by, &argc, argv);
    if (!argc || !strcmp(argv[0], "--help") || !strcmp(argv[0], "-h")) { help(); return argc ? 0 : 1; }
    while (at < sizeof(actions) / sizeof(actions[0]) && strcmp(argv[0], actions[at].name)) at++;
    if (at == sizeof(actions) / sizeof(actions[0])) return f_say_no(&schedule.by, "invalid_input", HELP, "unknown schedule command '%s'", argv[0]) ? 0 : 1;
    skip = actions[at].own || argc < 2 ? 1 : 2; name = argc > 1 ? argv[1] : "";
    if (!f_caller_project(&schedule.by) || f_path(schedule.root, F_PATH, schedule.by.records, "schedules") || (!actions[at].own && !schedule_find(&schedule, name))) return 1;
    return actions[at].run(&schedule, argc - skip, argv + skip);
}
