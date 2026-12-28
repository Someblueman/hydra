#include "fleet/runs/runs.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/run_status.h"
#include "fleet/workflow/workflow_bindings.h"
#include "fleet/workflow/workflow_drive.h"
#include "fleet/workflow/workflow_task.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

bool run_event(const char *directory, const char *type, const char *detail) {
    struct wdr_run run = {.dir = directory};
    return !wdr_event(&run, NULL, type, detail);
}

void run_count_start(const char *directory) {
    char count[16], state[32], path[F_PATH]; bool saved = true;
    f_record_copy(directory, "state", state, sizeof(state));
    if (!strcmp(state, "queued") && !f_record_has(directory, "started-at")) { (void)!f_record_put_number(directory, "started-at", (int64_t)time(NULL)); return; }
    if (!strcmp(state, "waiting-approval")) return;
    f_record_copy(directory, "recovery-count", count, sizeof(count));
    if (!*count || strspn(count, "0123456789") != strlen(count)) return;
    if (strlen(count) > 6 || strtol(count, NULL, 10) >= 999999) saved = f_record_put(directory, "recovery-count", "-");
    else saved = f_record_put_number(directory, "recovery-count", strtol(count, NULL, 10) + 1);
    if (!saved && !f_path(path, sizeof(path), directory, "recovery-count")) (void)remove(path);
}

/* Whether a driver has the lock. Before it says who drives the run, only the
 * lock names it; afterwards the run also says when it started, which tells it
 * from a later process with its number. */
static bool held(const char *directory, const char *lock) {
    char owner[32], holder[32];
    if (run_owner_active(directory)) return true;
    f_record_copy(directory, "owner-pid", owner, sizeof(owner)); f_record_copy(lock, "pid", holder, sizeof(holder));
    return *holder && strcmp(owner, holder) && !f_process_ended(holder);
}
static bool over(const char *directory) {
    static const char *const ends[] = {"succeeded", "failed", "cancelled", NULL}; char state[32];
    f_record_copy(directory, "state", state, sizeof(state));
    return f_listed(ends, state);
}
enum taken { TAKEN, REFUSED, OVER };
static enum taken take_lock(const struct f_caller *caller, const char *directory) {
    char lock[F_PATH];
    if (f_path(lock, sizeof(lock), directory, ".drive.lock")) return f_say_failed(caller) ? TAKEN : REFUSED;
    if (!f_lock_at(lock, "workflow drive", 1)) {
        if (held(directory, lock)) return f_say_no(caller, "already_running", "wait or cancel the run", "workflow owner is still alive") ? TAKEN : REFUSED;
        /* Left by an earlier release or under another host name, which
         * f_lock_at does not judge. */
        (void)f_remove_tree(lock);
        if (!f_lock_at(lock, "workflow drive", 1)) return f_say_no(caller, "already_running", "wait or cancel the run", "another process took up the run") ? TAKEN : REFUSED;
    }
    /* It may have ended since the caller looked. */
    if (!over(directory)) return TAKEN;
    f_unlock_at(lock);
    return OVER;
}
/* One process at a time judges the lock: a lock that another one is just
 * taking does not name its owner yet, and looks like one left behind. The
 * system frees this hold when the process ends. */
static enum taken take(const struct f_caller *caller, const char *directory) {
    int run = open(directory, O_RDONLY | O_CLOEXEC); enum taken result;
    if (run >= 0) (void)flock(run, LOCK_EX);
    result = take_lock(caller, directory);
    if (run >= 0) (void)close(run);
    return result;
}

/* A run with remote tasks has one coordinator, which keeps a lock for as long
 * as it lives. */
static bool needs_owner(const char *directory) {
    const char *owned = getenv("HYDRA_WORKFLOW_LOCKED_RUN");
    return !(owned && !strcmp(owned, directory)) && wb_has_tasks(directory);
}
int run_drive(const struct f_caller *caller, const char *directory) {
    char *argv[] = {(char *)directory, NULL}; enum taken taken;
    if (needs_owner(directory)) {
        json_object *busy;
        if (!wt_own(directory)) return run_resume(caller, directory);
        busy = f_error("workflow task", "coordinator_busy", "cannot acquire exclusive coordinator ownership");
        (void)f_emit(busy); json_object_put(busy);
        return 1;
    }
    if ((taken = take(caller, directory)) != TAKEN) return taken == REFUSED;
    run_count_start(directory);
    return wdr_main(1, argv);
}

int run_resume(const struct f_caller *caller, const char *directory) {
    char state[32], owner[32], before[64]; const char *owned = getenv("HYDRA_WORKFLOW_LOCKED_RUN");
    f_record_copy(directory, "state", state, sizeof(state)); f_record_copy(directory, "owner-pid", owner, sizeof(owner));
    if (over(directory)) return 0;
    if (!strcmp(state, "running") && run_owner_active(directory)) return f_say_no(caller, "already_running", "wait or cancel the run", "workflow owner is still active") ? 0 : 1;
    if (!wb_match(directory)) {
        (void)!f_record_put(directory, "state", "recovery-required");
        return f_say_no(caller, "binding_mismatch", "restore the recorded project and base commit", "recorded workflow bindings do not match this checkout") ? 0 : 1;
    }
    if (!owned || strcmp(owned, directory)) (void)run_event(directory, "run.resume_requested", "source=local-cli");
    if (!f_format(before, sizeof(before), "previous_owner=%s", owner)) (void)run_event(directory, "run.recovered", before);
    return run_drive(caller, directory);
}
