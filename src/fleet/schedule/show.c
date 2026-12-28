#include "fleet/schedule/schedule.h"
#include "fleet/state/heads.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#define SHOWN_FIRINGS 32

/* The firings in the order of the slots they are for. */
struct shown { char token[192]; int64_t slot; };
struct firings { char directory[F_PATH]; struct shown *rows; size_t count; };
static int visible(const struct dirent *entry) { return entry->d_name[0] != '.'; }
static int by_slot(const void *left, const void *right) {
    const struct shown *a = left, *b = right;
    return a->slot != b->slot ? (a->slot > b->slot) - (a->slot < b->slot) : strcmp(a->token, b->token);
}
static bool firings_load(const struct schedule *schedule, struct firings *firings) {
    struct dirent **entries = NULL; int count; char path[F_PATH];
    *firings = (struct firings){.rows = NULL};
    if (f_path(firings->directory, F_PATH, schedule->directory, "firings") || (count = scandir(firings->directory, &entries, visible, NULL)) < 0) return false;
    firings->rows = calloc((size_t)count + 1U, sizeof(*firings->rows));
    for (int i = 0; i < count; i++) {
        struct shown *row = firings->rows ? &firings->rows[firings->count] : NULL;
        if (row && !f_copy(row->token, sizeof(row->token), entries[i]->d_name) && !f_path(path, sizeof(path), firings->directory, row->token)) { row->slot = f_record_number(path, "slot"); firings->count++; }
        free(entries[i]);
    }
    free(entries);
    if (firings->rows) qsort(firings->rows, firings->count, sizeof(*firings->rows), by_slot);
    return firings->rows != NULL;
}

/* The values that both ways of showing a schedule begin with. */
struct facts { char state[16], every[16], kind[16], policy[16], installed[16], *workflow, *pool; int64_t created, interval, limit, last, missed; bool reboot; };
static void facts_load(const char *directory, struct facts *facts) {
    f_record_copy(directory, "state", facts->state, sizeof(facts->state)); f_record_copy(directory, "every", facts->every, sizeof(facts->every));
    f_record_copy(directory, "kind", facts->kind, sizeof(facts->kind)); f_record_copy(directory, "missed-policy", facts->policy, sizeof(facts->policy));
    f_record_copy(directory, "timer-installed", facts->installed, sizeof(facts->installed));
    facts->workflow = f_record_text(directory, "workflow"); facts->pool = f_record_text(directory, "pool");
    facts->created = f_record_number(directory, "created-at"); facts->interval = f_record_number(directory, "interval-seconds");
    facts->limit = f_record_number(directory, "catch-up-limit"); facts->last = f_record_number(directory, "last-slot");
    facts->missed = f_record_number(directory, "missed-total"); facts->reboot = f_record_is(directory, "reboot-recovery", "true");
}
static void facts_free(struct facts *facts) { free(facts->workflow); free(facts->pool); }
/* "-" stands for none in the record. */
static const char *named(const char *value) { return value && strcmp(value, "-") ? value : ""; }
static const char *owner_of(const struct facts *facts) { return strcmp(facts->kind, "pool-add") ? "timer-process" : "pool-worker"; }

static void print_timers(const struct schedule *schedule) {
    struct timer timer; bool usable = timer_load(schedule, &timer);
    putchar('{');
    for (size_t i = 0; i < 3; i++) {
        char *text = usable ? timer_text(&timer, timer_formats[i]) : NULL;
        /* The entry without its last newline, as `$(...)` gives it. */
        if (text && *text) text[strlen(text) - 1] = '\0';
        printf("%s\"%s\":", i ? "," : "", timer_formats[i]); f_print_json(text ? text : "");
        free(text);
    }
    putchar('}');
    timer_free(&timer);
}
static void print_submission(const char *directory, const struct facts *facts) {
    char wake[F_RECORD_NAME];
    printf(",\"submission\":{\"kind\":\"%s\",\"workflow\":", facts->kind); f_print_json_or_null(named(facts->workflow));
    fputs(",\"pool\":", stdout); f_print_json_or_null(named(facts->pool));
    f_record_copy(directory, "wake", wake, sizeof(wake));
    if (*wake) printf(",\"wake\":\"%s\"", wake);
    putchar('}');
}
void schedule_print_status(const struct schedule *schedule) {
    struct facts facts; struct firings firings; time_t now = time(NULL); char digest[72];
    facts_load(schedule->directory, &facts); f_record_copy(schedule->directory, "manifest-digest", digest, sizeof(digest));
    printf("{\"schedule\":\"%s\",\"state\":\"%s\",\"created_at\":%" PRId64 ",\"manifest_digest\":\"%s\",\"every\":\"%s\",\"interval_seconds\":%" PRId64, schedule->name, facts.state, facts.created, digest, facts.every, facts.interval);
    print_submission(schedule->directory, &facts);
    printf(",\"execution_owner\":\"%s\",\"missed_policy\":\"%s\",\"catch_up_limit\":%" PRId64 ",\"reboot_recovery\":%s,\"last_slot\":", owner_of(&facts), facts.policy, facts.limit, facts.reboot ? "true" : "false");
    if (facts.last) printf("%" PRId64, facts.last); else fputs("null", stdout);
    printf(",\"next_slot\":%" PRId64 ",\"missed_total\":%" PRId64 ",\"timer_installed\":", facts.interval ? schedule_slot((int64_t)now, facts.interval, schedule_zone(now)) + facts.interval : 0, facts.missed);
    f_print_json_or_null(facts.installed); fputs(",\"firings\":[", stdout);
    if (firings_load(schedule, &firings))
        for (size_t first = firings.count > SHOWN_FIRINGS ? firings.count - SHOWN_FIRINGS : 0, i = first; i < firings.count; i++) { if (i > first) putchar(','); schedule_print_firing(firings.directory, firings.rows[i].token); }
    fputs("],\"timer\":", stdout); print_timers(schedule); putchar('}');
    free(firings.rows); facts_free(&facts);
}

bool schedule_show_timers(const struct schedule *schedule, const char *format) {
    char *argv[] = {(char *)"uname", (char *)"-s", NULL}, *system; struct timer timer; bool all = !strcmp(format, "all"), usual = !strcmp(format, "default"), usable = timer_load(schedule, &timer);
    const char *native = "systemd";
    if (usual && (system = f_answer_line(argv))) { if (!strcmp(system, "Darwin")) native = "launchd"; free(system); }
    for (size_t i = 0; usable && i < 3; i++) {
        const char *kind = timer_formats[i]; char *text;
        if (!all && strcmp(kind, format) && !(usual && (!i || !strcmp(kind, native)))) continue;
        text = timer_text(&timer, kind);
        printf("\nHost timer entry (%s):\n%s", kind, text ? text : "");
        free(text);
    }
    timer_free(&timer);
    return usable;
}
static void show_firings(const struct schedule *schedule) {
    static const char *const names[] = {"exit-code", "run-id", "task-id"}; struct firings firings; bool loaded = firings_load(schedule, &firings);
    for (size_t i = 0; loaded && i < firings.count; i++) {
        char path[F_PATH], state[16], trigger[16], values[3][F_RECORD_NAME];
        if (f_path(path, sizeof(path), firings.directory, firings.rows[i].token)) continue;
        f_record_copy(path, "state", state, sizeof(state)); f_record_copy(path, "trigger", trigger, sizeof(trigger));
        for (size_t v = 0; v < 3; v++) { f_record_copy(path, names[v], values[v], sizeof(values[v])); if (!*values[v]) memcpy(values[v], "-", 2); }
        printf("  firing %s: %s (slot %" PRId64 ", %s, exit %s, run %s, task %s)\n", firings.rows[i].token, state, firings.rows[i].slot, trigger, values[0], values[1], values[2]);
    }
    free(firings.rows);
}
static void slot_text(char text[32], int64_t slot, const char *none) { if (slot ? f_format(text, 32, "%" PRId64, slot) : f_copy(text, 32, none)) *text = '\0'; }
bool schedule_show_status(const struct schedule *schedule, const char *format) {
    struct facts facts; char last[32]; bool installed;
    facts_load(schedule->directory, &facts); slot_text(last, facts.last, "none");
    printf("Schedule %s: %s, every %s, %s", schedule->name, facts.state, facts.every, facts.kind);
    if (*named(facts.workflow)) printf(" workflow=%s", facts.workflow);
    if (*named(facts.pool)) printf(" pool=%s", facts.pool);
    printf("\n  execution owner: %s; missed runs: %s (limit %" PRId64 "); reboot recovery: %s; last slot: %s; missed total: %" PRId64 "\n", owner_of(&facts), facts.policy, facts.limit, facts.reboot ? "true" : "false", last, facts.missed);
    show_firings(schedule);
    installed = *facts.installed && !strcmp(format, "default");
    if (installed) printf("  timer: installed by Hydra (%s); hydra schedule uninstall %s takes it away\n", facts.installed, schedule->name);
    facts_free(&facts);
    return installed || schedule_show_timers(schedule, format);
}

static int only_records(const struct dirent *entry) { return f_record_name(entry->d_name); }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
static void list_one(const struct schedule *schedule, bool first) {
    struct facts facts; char last[32];
    facts_load(schedule->directory, &facts); slot_text(last, facts.last, schedule->by.json ? "null" : "none");
    if (schedule->by.json) printf("%s{\"schedule\":\"%s\",\"state\":\"%s\",\"every\":\"%s\",\"kind\":\"%s\",\"last_slot\":%s,\"missed_total\":%" PRId64 "}", first ? "" : ",", schedule->name, facts.state, facts.every, facts.kind, last, facts.missed);
    else printf("%s\t%s\tevery=%s\t%s\tlast-slot=%s\tmissed=%" PRId64 "\n", schedule->name, facts.state, facts.every, facts.kind, last, facts.missed);
    facts_free(&facts);
}
int schedule_list(struct schedule *schedule) {
    struct dirent **entries = NULL; int count = scandir(schedule->root, &entries, only_records, by_name); bool first = true;
    if (schedule->by.json) { f_say_data(&schedule->by, "list"); fputs("{\"schedules\":[", stdout); }
    for (int i = 0; i < count; i++) {
        if (!f_copy(schedule->name, sizeof(schedule->name), entries[i]->d_name) && !f_path(schedule->directory, F_PATH, schedule->root, entries[i]->d_name) && f_record_has(schedule->directory, "schedule-id")) {
            list_one(schedule, first); first = false;
        }
        free(entries[i]);
    }
    free(entries);
    if (schedule->by.json) puts("]}}"); else if (first) puts("No schedules");
    return 0;
}
