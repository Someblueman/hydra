#include "fleet/schedule/schedule.h"
#include "fleet/state/heads.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MOST_FIRINGS 17 /* the most that --catch-up-limit allows, and this slot */

int64_t schedule_zone(time_t when) {
    struct tm local; char text[8]; int64_t minutes;
    if (!localtime_r(&when, &local) || strftime(text, sizeof(text), "%z", &local) != 5) return 0;
    minutes = strtoll(text + 3, NULL, 10); text[3] = '\0';
    minutes += 60 * strtoll(text + 1, NULL, 10);
    return (text[0] == '-' ? -60 : 60) * minutes;
}
int64_t schedule_slot(int64_t when, int64_t interval, int64_t zone) {
    int64_t at = interval >= 7200 ? when + zone : when;
    return at - at % interval;
}
struct missed schedule_missed(int64_t last, int64_t slot, int64_t interval, bool catch_up, int64_t limit) {
    struct missed missed = {0, 0, 0};
    if (last && last < slot) missed.detected = (slot - last) / interval - 1;
    if (missed.detected < 0) missed.detected = 0;
    if (catch_up) missed.caught_up = missed.detected < limit ? missed.detected : limit;
    missed.skipped = missed.detected - missed.caught_up;
    return missed;
}

/* What one run-now does. */
struct firing { char token[192]; const char *trigger; int64_t slot; bool fresh; };
struct turn { struct firing firings[MOST_FIRINGS]; size_t count; int64_t slot; struct missed missed; };

static void plan_slot(const struct schedule *schedule, struct turn *turn, int64_t slot, const char *trigger) {
    struct firing firing = {.trigger = trigger, .slot = slot};
    if (turn->count < MOST_FIRINGS && !f_format(firing.token, sizeof(firing.token), "%s-%" PRId64, schedule->name, slot)) turn->firings[turn->count++] = firing;
}
static bool plan(const struct schedule *schedule, const char *token, struct turn *turn) {
    const char *directory = schedule->directory; int64_t interval = f_record_number(directory, "interval-seconds"); time_t now = time(NULL);
    bool catch_up = f_record_is(directory, "missed-policy", "catch-up");
    if (interval < 60) return false;
    turn->slot = schedule_slot((int64_t)now, interval, schedule_zone(now));
    if (token) {
        turn->count = 1; turn->firings[0] = (struct firing){.trigger = "run-now", .slot = turn->slot};
        return !f_copy(turn->firings[0].token, sizeof(turn->firings[0].token), token);
    }
    turn->missed = schedule_missed(f_record_number(directory, "last-slot"), turn->slot, interval, catch_up, f_record_number(directory, "catch-up-limit"));
    for (int64_t left = turn->missed.caught_up; left > 0; left--) plan_slot(schedule, turn, turn->slot - left * interval, "catch-up");
    plan_slot(schedule, turn, turn->slot, "run-now");
    if (!turn->missed.detected) return true;
    return f_record_put_number(directory, "missed-total", f_record_number(directory, "missed-total") + turn->missed.skipped) &&
        schedule_event(schedule, "schedule.missed", "policy=%s detected=%" PRId64 " caught_up=%" PRId64 " skipped=%" PRId64, catch_up ? "catch-up" : "skip",
            turn->missed.detected, turn->missed.caught_up, turn->missed.skipped);
}
/* Whoever makes the directory of a token submits it; for everyone else it was
 * fired already. */
static bool record(const struct schedule *schedule, struct firing *firing) {
    char firings[F_PATH], path[F_PATH];
    if (f_path(firings, sizeof(firings), schedule->directory, "firings") || f_path(path, sizeof(path), firings, firing->token)) return false;
    if (f_present(path) != F_MISSING) return schedule_event(schedule, "schedule.deduplicated", "token=%s", firing->token);
    firing->fresh = true;
    return f_record_make(firings, firing->token) && f_record_put_number(path, "slot", firing->slot) && f_record_put_number(path, "fired-at", (int64_t)time(NULL)) &&
        f_record_put(path, "trigger", firing->trigger) && f_record_put(path, "state", "submitting") && f_record_put_number(path, "owner-pid", (int64_t)getpid()) &&
        schedule_event(schedule, "schedule.fired", "token=%s slot=%" PRId64 " trigger=%s", firing->token, firing->slot, firing->trigger);
}
static bool plan_locked(const struct schedule *schedule, const char *token, struct turn *turn) {
    bool done;
    if (!schedule_lock(schedule)) return false;
    done = plan(schedule, token, turn);
    for (size_t i = 0; done && i < turn->count; i++) done = record(schedule, &turn->firings[i]);
    if (done && f_record_number(schedule->directory, "last-slot") < turn->slot) done = f_record_put_number(schedule->directory, "last-slot", turn->slot);
    schedule_unlock(schedule);
    return done ? true : f_say_failed(&schedule->by);
}

/* The public command that does the work. It owns a workflow run or a pool
 * worker until it ends; adding a task to a pool only queues it. */
struct submission { char kind[16], *workflow, *pool, *wake, worker[F_RECORD_NAME + 16]; const char *argv[10]; };
static bool submission_load(const struct schedule *schedule, struct submission *s) {
    const char *directory = schedule->directory;
    f_record_copy(directory, "kind", s->kind, sizeof(s->kind));
    s->workflow = f_record_text(directory, "workflow"); s->pool = f_record_text(directory, "pool"); s->wake = f_record_text(directory, "wake");
    if (!s->workflow || !s->pool || !s->wake || f_format(s->worker, sizeof(s->worker), "schedule-%s", schedule->name)) return false;
    {
        const struct { const char *kind, *argv[8]; } ways[] = {{"workflow", {"workflow", "run", s->workflow}}, {"pool-add", {"pool", "add", s->pool, "--workflow", s->workflow, "--seal", "--json"}},
            {"pool-run", {"pool", "run", s->pool, "--worker", s->worker, "--json"}}, {"wake", {"wake", "run", s->wake, "--json"}}};
        for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
            if (strcmp(ways[i].kind, s->kind)) continue;
            s->argv[0] = f_hydra;
            memcpy(&s->argv[1], ways[i].argv, sizeof(ways[i].argv));
            return true;
        }
    }
    return false;
}
static void submission_free(struct submission *s) { free(s->workflow); free(s->pool); free(s->wake); }

/* What the command said it started: a run on its first line, or a task. */
static bool keep_result(const char *kind, const char *path, char run[64], char task[F_RECORD_NAME]) {
    char file[F_PATH]; json_object *answer = NULL, *data; const char *id;
    if (!strcmp(kind, "workflow")) {
        f_record_copy(path, "stdout", run, 64);
        if (!f_valid_id(run, "run_")) *run = '\0';
        return !*run || f_record_put(path, "run-id", run);
    }
    if (strcmp(kind, "pool-add") || f_path(file, sizeof(file), path, "stdout") || f_load_json(file, 65536, &answer) != F_FOUND) return true;
    data = f_field(answer, "data"); id = data ? f_string(data, "task_id") : NULL;
    if (id && f_copy(task, F_RECORD_NAME, id)) *task = '\0';
    json_object_put(answer);
    return !*task || f_record_put(path, "task-id", task);
}
/* The event is written under the lock, like every other; without it the
 * firing's own record still says how it ended. */
static bool ended(const struct schedule *schedule, const struct firing *firing, int code, const char *run, const char *task) {
    bool done;
    if (!schedule_lock(schedule)) return false;
    done = schedule_event(schedule, "schedule.submitted", "token=%s exit=%d run=%s task=%s", firing->token, code, *run ? run : "-", *task ? task : "-");
    schedule_unlock(schedule);
    return done;
}
static int wait_for(pid_t child) {
    int status = 0; pid_t ended;
    if (child < 0) return 127;
    while ((ended = waitpid(child, &status, 0)) < 0 && errno == EINTR) {}
    return ended < 0 ? 127 : f_exit_code(status);
}
/* Runs the command and records how it ended. False when it failed or could
 * not be recorded. */
static bool submit(const struct schedule *schedule, const struct firing *firing, const char *path) {
    struct submission s = {.workflow = NULL}; char run[64] = "", task[F_RECORD_NAME] = ""; int code = 127; bool kept;
    if (submission_load(schedule, &s)) code = wait_for(f_caller_start(&schedule->by, (char *const *)s.argv, path));
    kept = keep_result(s.kind, path, run, task) && f_record_put_number(path, "exit-code", code) && f_record_put_number(path, "completed-at", (int64_t)time(NULL)) &&
        f_record_put(path, "state", code ? "failed" : "finished") && ended(schedule, firing, code, run, task);
    submission_free(&s);
    if (!schedule->by.json) printf("Fired %s: exit %d%s%s%s%s\n", firing->token, code, *run ? " run " : "", run, *task ? " task " : "", task);
    if (!kept) fprintf(stderr, "Error: the end of firing %s could not be recorded\n", firing->token);
    return kept && !code;
}

static void print_number_or_null(const char *directory, const char *name) {
    if (f_record_is(directory, name, "") || !f_record_has(directory, name)) fputs("null", stdout);
    else printf("%" PRId64, f_record_number(directory, name));
}
static void print_id_or_null(const char *directory, const char *name) {
    char id[F_RECORD_NAME];
    f_record_copy(directory, name, id, sizeof(id)); f_print_json_or_null(id);
}
void schedule_print_firing(const char *firings, const char *token) {
    char path[F_PATH], trigger[16], state[16];
    if (f_path(path, sizeof(path), firings, token)) { fputs("null", stdout); return; }
    f_record_copy(path, "trigger", trigger, sizeof(trigger)); f_record_copy(path, "state", state, sizeof(state));
    printf("{\"token\":\"%s\",\"slot\":%" PRId64 ",\"trigger\":\"%s\",\"state\":\"%s\",\"fired_at\":%" PRId64 ",\"exit_code\":", token, f_record_number(path, "slot"), trigger, state, f_record_number(path, "fired-at"));
    print_number_or_null(path, "exit-code");
    fputs(",\"run_id\":", stdout); print_id_or_null(path, "run-id"); fputs(",\"task_id\":", stdout); print_id_or_null(path, "task-id");
    putchar('}');
}
static void print_turn(const struct schedule *schedule, const struct turn *turn, const char *firings) {
    const struct missed *missed = &turn->missed; bool comma = false;
    f_say_data(&schedule->by, "run-now");
    printf("{\"schedule\":\"%s\",\"slot\":%" PRId64 ",\"fired\":[", schedule->name, turn->slot);
    for (size_t i = 0; i < turn->count; i++) if (turn->firings[i].fresh) { if (comma) putchar(','); schedule_print_firing(firings, turn->firings[i].token); comma = true; }
    fputs("],\"deduplicated\":[", stdout); comma = false;
    for (size_t i = 0; i < turn->count; i++) if (!turn->firings[i].fresh) { printf("%s\"%s\"", comma ? "," : "", turn->firings[i].token); comma = true; }
    printf("],\"missed\":{\"policy\":\"%s\",\"detected\":%" PRId64 ",\"caught_up\":%" PRId64 ",\"skipped\":%" PRId64 "}}}\n",
        f_record_is(schedule->directory, "missed-policy", "catch-up") ? "catch-up" : "skip", missed->detected, missed->caught_up, missed->skipped);
}
int schedule_fire(struct schedule *schedule, const char *token) {
    struct turn turn = {.count = 0}; char firings[F_PATH], path[F_PATH]; int result = 0;
    if (!plan_locked(schedule, token, &turn) || f_path(firings, sizeof(firings), schedule->directory, "firings")) return 1;
    for (size_t i = 0; i < turn.count; i++)
        if (turn.firings[i].fresh && (f_path(path, sizeof(path), firings, turn.firings[i].token) || !submit(schedule, &turn.firings[i], path))) result = 1;
    if (schedule->by.json) { print_turn(schedule, &turn, firings); return result; }
    for (size_t i = 0; i < turn.count; i++) if (!turn.firings[i].fresh) printf("Deduplicated %s: already fired for this slot\n", turn.firings[i].token);
    if (turn.missed.detected)
        printf("Missed slots: %" PRId64 " detected, %" PRId64 " caught up, %" PRId64 " skipped (%s)\n", turn.missed.detected, turn.missed.caught_up, turn.missed.skipped,
            f_record_is(schedule->directory, "missed-policy", "catch-up") ? "catch-up" : "skip");
    return result;
}
