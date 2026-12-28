#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/land/land.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The end of an epic: it lands, or it leaves the list. */

struct whole { const struct epic_ref *ref; const struct epic *epic; char tree[F_PATH], target[F_PATH], commit[COMMIT], into[256]; const char *open; bool keep; };

/* --- was it checked together --- */

static char *files_of(const char *tree, const char *commit) {
    char name[COMMIT + 16];
    return f_format(name, sizeof(name), "%s^{tree}", commit) ? NULL : git_answer(tree, (const char *const[]){"rev-parse", name, NULL});
}
/* Whether one part's checks ran on exactly the files the epic's branch has. */
static bool together(const struct whole *whole) {
    char *now = files_of(whole->tree, whole->commit); bool found = false;
    for (size_t i = 0; now && !found && i < whole->epic->count; i++) {
        char run[F_PATH], line[600], *files;
        if (!*whole->epic->part[i].run || f_format(run, sizeof(run), "%s/workflows/runs/%s", whole->ref->by.records, whole->epic->part[i].run)) continue;
        f_record_copy(run, "landed", line, sizeof(line));
        line[strcspn(line, " \t")] = '\0';
        files = *line && strlen(line) < COMMIT ? files_of(whole->tree, line) : NULL;
        found = files && !strcmp(files, now);
        free(files);
    }
    free(now);
    return found;
}
/* Says what the goal's criteria say about the commit that lands. True when
 * they were measured there, so that something did check the whole. */
static bool goal_told(const struct whole *whole) {
    const struct epic *epic = whole->epic; struct hydra_text text = {0}; char *failing;
    if (!epic->criteria) return false;
    if (!epic->current) { printf("Note: the criteria of the goal were not measured on this commit; hydra epic measure %s does that.\n", epic->id); return false; }
    for (size_t i = 0; i < epic->criteria; i++) if (epic->criterion[i].verdict != EPIC_PASS) hydra_text_format(&text, "%s%s", text.length ? ", " : "", epic->criterion[i].id);
    failing = hydra_text_take(&text);
    if (failing && *failing) printf("Note: %zu of %zu criteria of the goal pass on this commit. These do not: %s\n", epic->passing, epic->criteria, failing);
    else printf("All %zu criteria of the goal pass on this commit.\n", epic->criteria);
    free(failing);
    return true;
}

/* --- land --- */

static bool landed(struct whole *whole) {
    const struct epic_ref *ref = whole->ref; char branch[256], message[300], next[F_PATH + 400]; struct landing landing = {.message = message, .next = next};
    const struct land_epic how = {.id = ref->id, .records = ref->directory, .open = whole->open, .keep = whole->keep};
    if (f_format(branch, sizeof(branch), "%s-epic", ref->id) || f_format(message, sizeof(message), "Land the epic %s", ref->id) || f_format(next, sizeof(next), "merge %s into the epic in %s, commit there, and land again", whole->into, whole->tree)) return false;
    f_git_isolate_config();
    return landing_make(&landing, branch, whole->commit, whole->target, whole->into) && land_epic(&landing, &how);
}
static bool may_land(struct whole *whole, bool so_far) {
    const struct epic_ref *ref = whole->ref; const struct f_caller *by = &ref->by; char next[400];
    if (*whole->open && !so_far) {
        if (f_format(next, sizeof(next), "see hydra epic status %s, or land what is there with hydra epic land %s --so-far", ref->id, ref->id)) *next = '\0';
        return f_say_no(by, "not_finished", next, "these parts are not done: %s", whole->open);
    }
    if (!tracked_clean(whole->tree)) return f_say_no(by, "dirty_epic", "commit them there or undo them, then land again", "the epic's worktree %s has uncommitted changes", whole->tree);
    if (!commit_of(whole->tree, "HEAD", whole->commit) || !epic_checkout(by, whole->target)) return false;
    branch_of(whole->target, whole->into, sizeof(whole->into));
    return *whole->into || f_say_no(by, "detached_target", "switch to the branch to land into", "your checkout at %s is not on a branch", whole->target);
}
static bool has_results(struct whole *whole) {
    const struct epic_ref *ref = whole->ref; const struct f_caller *by = &ref->by; struct epic_outer outer; char next[200];
    if (epic_has(ref, "landed")) return f_say_no(by, "epic_closed", "see hydra epic status", "%s is already landed", ref->id);
    if (epic_outer(ref, &outer)) {
        if (f_format(next, sizeof(next), "land the whole with hydra epic land %s", outer.id)) *next = '\0';
        return f_say_no(by, "inner_epic", next, "%s is the part %s of the epic %s: Hydra merges it onto that epic's branch when its parts are done", ref->id, outer.part, outer.id);
    }
    if (epic_tree(ref, whole->tree)) return true;
    if (f_format(next, sizeof(next), "see hydra epic status %s", ref->id)) *next = '\0';
    return f_say_no(by, "not_approved", next, "%s has no branch with results", ref->id);
}
static bool land(struct whole *whole, bool so_far) {
    struct epic *epic = calloc(1, sizeof(*epic)); char *open = NULL; bool good = false;
    if (epic && has_results(whole) && epic_open(whole->ref, epic)) {
        whole->epic = epic; whole->open = open = epic_parts_where(epic, epic_part_unfinished);
        if (open && may_land(whole, so_far)) {
            if (!goal_told(whole) && !together(whole)) puts("Note: the parts were checked one by one; no check ran on all of this together.");
            good = landed(whole);
        }
        epic_free(epic);
    }
    free(open); free(epic);
    return good;
}
/* A part counts as done once its commit is on the epic's branch, a moment
 * before what its checks ran on is recorded. */
static bool settled(const struct epic_ref *ref) {
    if (!epic_lock(ref, "land an epic")) return false;
    epic_unlock(ref);
    return true;
}
int epic_land(struct f_caller *by, int argc, char **argv) {
    const char *name = ""; bool so_far = false; struct epic_ref ref = {.by = *by}; struct whole whole = {.ref = &ref};
    const struct f_option options[] = {{.name = "--so-far", .flag = &so_far}, {.name = "--keep-head", .flag = &whole.keep}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, &name, 1, "name at most one epic"}, argc, argv)) return 1;
    return f_by_user(by, "land an epic", "land it from your own terminal with hydra epic land") && epic_meant(&ref, name) && settled(&ref) && land(&whole, so_far) ? 0 : 1;
}

/* --- remove --- */

int epic_remove(struct f_caller *by, int argc, char **argv) {
    struct epic_ref ref = {.by = *by}; struct epic *epic; char *running = NULL; bool good = false;
    if (argc != 1) return epic_misused(by, "remove needs one epic") ? 0 : 1;
    if (!f_by_user(by, "remove an epic", "do it from your own terminal") || !epic_meant(&ref, argv[0]) || !(epic = calloc(1, sizeof(*epic)))) return 1;
    if (epic_open(&ref, epic)) {
        if ((running = epic_parts_where(epic, epic_part_running)) && *running) (void)f_say_no(by, "part_running", "wait for them, or cancel their runs with hydra workflow cancel", "these parts are running: %s", running);
        else good = f_record_put_number(ref.directory, "removed", (int64_t)time(NULL)) || f_say_failed(by);
        epic_free(epic);
    }
    if (good) printf("Removed the epic %s from the list. Its branches and heads are kept.\n", ref.id);
    free(running); free(epic);
    return good ? 0 : 1;
}
