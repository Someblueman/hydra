#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/workflow/run_status.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define OWNER_SECONDS 60

/* --- parts in trouble --- */

static void told(void *context, enum epic_recovery kind, const struct epic_part *part, long tried, long allowed, const char *why) {
    struct epic_run *run = context; const struct epic_ref *ref = run->ref; struct hydra_text text = {0}; char *line;
    run->stale = true;
    switch (kind) {
        case EPIC_AGAIN: hydra_text_format(&text, "the part %s failed and is tried again, attempt %ld of %ld: %s", part->id, tried + 1, allowed + 1, why); break;
        case EPIC_AGAIN_AFTER_CONFLICT:
            hydra_text_format(&text, "the result of the part %s conflicts with what other parts merged, so the part is done again on the epic's branch as it is now, attempt %ld of %ld", part->id, tried + 1, allowed + 1); break;
        case EPIC_PLANNED_ANEW: hydra_text_format(&text, "the part %s failed after %ld attempts, so an agent plans it anew with the user, who approves that plan: %s", part->id, tried + 1, why); break;
        case EPIC_STALLED: hydra_text_format(&text, "the part %s gave no sign of life for a while; see hydra plan status %s, and go on with hydra workflow resume %s", part->id, part->run, part->run); break;
    }
    if ((line = hydra_text_take(&text))) {
        printf("Epic %s: %s\n", ref->id, line);
        epic_tell_owner(ref, "Hydra: in the epic %s, %s. Tell the user; do not repair it yourself.", ref->id, line);
    }
    free(line);
}
static void recover(struct epic_run *run) {
    epic_recover(&run->epic, epic_has(run->ref, "retries") ? (long)f_record_number(run->ref->directory, "retries") : 1, told, run);
}

/* --- the round --- */

static void merge_done(struct epic_run *run, bool again) {
    for (size_t i = 0; i < run->epic.count && !f_stopped; i++) {
        const size_t at = run->epic.order[i]; const enum epic_state state = run->epic.part[at].state;
        if (state == EPIC_MERGING || (again && state == EPIC_CONFLICT)) epic_merge(run, at);
    }
}
struct turn { char id[EPIC_TEXT]; bool ready; };
/* A new version of the epic may be approved meanwhile, so each part is looked
 * up again by its name. */
static void take_turn(struct epic_run *run, const struct turn *turn) {
    int at;
    if (!epic_run_fresh(run) || (at = plan_index(run->epic.parts, turn->id)) < 0) return;
    if (turn->ready) epic_start_ready(run, (size_t)at); else epic_start_proposed(run, (size_t)at);
}
static void start_possible(struct epic_run *run) {
    struct turn turns[EPIC_PARTS]; size_t count = 0;
    for (size_t i = 0; i < run->epic.count; i++) {
        const struct epic_part *part = &run->epic.part[run->epic.order[i]]; const bool proposed = part->state == EPIC_PROPOSED && !part->planned && !part->milestone && !*part->child;
        if ((part->state == EPIC_READY || proposed) && !f_copy(turns[count].id, EPIC_TEXT, part->id)) turns[count++].ready = !proposed;
    }
    for (size_t i = 0; i < count && !f_stopped; i++) take_turn(run, &turns[i]);
}
/* Says once that every part is done. */
static bool finished(struct epic_run *run) {
    const struct epic_ref *ref = run->ref; struct epic_outer outer; const bool said = epic_has(ref, "finished");
    if (!epic_run_fresh(run)) return false;
    if (run->epic.done < run->epic.count) return true;
    if (epic_outer(ref, &outer)) {
        /* The epic this one is a part of merges it; that takes a lock of its own. */
        epic_detached(&ref->by, (const char *const[]){"epic", "--advance", outer.id, "-", NULL});
        if (!said && f_record_put_number(ref->directory, "finished", (int64_t)time(NULL))) printf("Every part of %s is done. Its result goes onto the branch of the epic %s.\n", ref->id, outer.id);
        return true;
    }
    if (said) return true;
    if (!f_record_put_number(ref->directory, "finished", (int64_t)time(NULL))) return f_say_failed(&ref->by);
    printf("Every part of %s is done. Land it with: hydra epic land %s\n", ref->id, ref->id);
    epic_tell_owner(ref, "Hydra: every part of the epic %s is done. Tell the user, who lands it with hydra epic land %s. Do not land it yourself.", ref->id, ref->id);
    return true;
}
/* A launch that never got as far as a record of its own is not under way. */
static void drop_launches(const struct epic_ref *ref) {
    char parts[F_PATH], own[F_PATH], digest[72], launch[F_PATH]; struct f_names names;
    if (f_path(parts, sizeof(parts), ref->directory, "parts") || !f_names_load(&names, parts, "")) return;
    for (size_t i = 0; i < names.count; i++) {
        if (f_path(own, sizeof(own), parts, names.names[i]) || !f_record_file(own, "launch")) continue;
        f_record_copy(own, "launch", digest, sizeof(digest));
        if (!f_format(launch, sizeof(launch), "workflows/launches/%s", digest) && *digest && f_record_directory(ref->by.records, launch)) continue;
        epic_forget(own, "launch");
    }
    f_names_free(&names);
}
static bool one_round(struct epic_run *run, bool again) {
    const bool paused = epic_has(run->ref, "paused");
    drop_launches(run->ref);
    if (!epic_run_fresh(run)) return f_say_failed(&run->ref->by);
    merge_done(run, again);
    if (!paused && epic_run_fresh(run)) recover(run);
    /* Merging can change what is ready. */
    if (!epic_run_fresh(run)) return false;
    if (!epic_has(run->ref, "paused")) start_possible(run);
    return !f_stopped && finished(run);
}
bool epic_advance(const struct epic_ref *ref, bool again) {
    struct epic_run *run; bool done, due;
    if (!epic_has(ref, "approved.json") || epic_has(ref, "landed") || epic_has(ref, "removed")) return true;
    if (!(run = calloc(1, sizeof(*run)))) return f_say_failed(&ref->by);
    run->ref = ref; run->stale = true;
    if (!epic_tree(ref, run->tree)) { free(run); return epic_tree_missing(ref); }
    epic_own_environment();
    /* Parts start and end side by side, so what runs here meets their locks. */
    if (setenv("HYDRA_LOCK_RETRIES", "200", 0) || !epic_lock(ref, "advance an epic")) { free(run); return false; }
    done = one_round(run, again);
    epic_unlock(ref);
    due = done && run->epic.criteria && !run->epic.current;
    epic_free(&run->epic); free(run);
    /* In a process of its own, so that no command waits for the checks. */
    if (due) epic_detached(&ref->by, (const char *const[]){"epic", "--measure", ref->id, NULL});
    return done;
}

/* --- in the background --- */

static bool to_log(const struct epic_ref *ref) {
    char path[F_PATH]; int log; bool done;
    if (f_path(path, sizeof(path), ref->directory, "advance.log") || (log = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600)) < 0) return false;
    (void)fflush(NULL);
    done = dup2(log, STDOUT_FILENO) >= 0 && dup2(log, STDERR_FILENO) >= 0;
    close(log);
    return done;
}
int epic_advance_after(struct f_caller *by, const char *id, const char *run) {
    struct epic_ref ref; char directory[F_PATH];
    if (!f_caller_project(by) || !epic_ref_to(&ref, by, id) || f_format(directory, sizeof(directory), "%s/workflows/runs/%s", by->records, run)) return 1;
    /* The driver still retires the run's verifier heads. */
    for (int second = 0; second < OWNER_SECONDS && !f_stopped && run_owner_active(directory); second++) f_pause(1000);
    return !f_stopped && to_log(&ref) && epic_advance(&ref, false) ? 0 : 1;
}
