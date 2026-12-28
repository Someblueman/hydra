#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* What the user does about one part, and what a review decides. */

/* The part that a command is about, in an approved epic. */
struct picked { struct epic_ref ref; struct epic *epic; const struct epic_part *part; char own[F_PATH], see[160]; };
static bool pick(struct picked *picked, const char *name, const char *id) {
    int at;
    if (!epic_meant(&picked->ref, name) || !epic_approved(&picked->ref)) return false;
    if (f_format(picked->see, sizeof(picked->see), "see hydra epic status %s", picked->ref.id) || !(picked->epic = calloc(1, sizeof(*picked->epic))) || !epic_open(&picked->ref, picked->epic)) return false;
    if ((at = plan_index(picked->epic->parts, id)) >= 0) picked->part = &picked->epic->part[at];
    return f_format(picked->own, F_PATH, "%s/parts/%s", picked->ref.directory, id) == 0;
}
static void drop(struct picked *picked) { if (picked->epic) epic_free(picked->epic); free(picked->epic); }
static bool goes_on(const struct picked *picked) { return epic_advance(&picked->ref, false) && !epic_status_print(&picked->ref); }
static bool now_in(const struct picked *picked, const char *name) { return (!f_mkdirs(picked->own) && f_record_put_number(picked->own, name, (int64_t)time(NULL))) || f_say_failed(&picked->ref.by); }

/* --- retry, replan and done --- */

/* Sets aside what was started for the part, so that it can start again. */
static bool set_aside(const struct picked *picked) {
    if (f_mkdirs(picked->own) || (*picked->part->run && !f_record_put(picked->own, "retried", picked->part->run))) return f_say_failed(&picked->ref.by);
    epic_forget(picked->own, "launch"); epic_forget(picked->own, "problem"); epic_forget(picked->own, "head");
    return true;
}
static bool wrong_state(const struct picked *picked, const char *done) {
    return f_say_no(&picked->ref.by, "part_state", picked->see, "%s is %s, so it cannot be %s", picked->part->id, epic_state_name(picked->part->state), done);
}
static bool retry(const struct picked *picked) {
    const struct epic_part *part = picked->part; const int64_t tries = f_record_number(picked->own, "attempt"); char next[EPIC_TEXT * 2 + 200];
    if (part->state != EPIC_FAILED) return wrong_state(picked, "tried again");
    if (part->milestone) { epic_forget(picked->own, "problem"); epic_forget(picked->own, "head"); return true; }
    if (!part->planned && f_record_file(picked->own, "head")) {
        if (f_format(next, sizeof(next), "ask its agent for a new plan with hydra switch %s, or start over with hydra epic replan %s", part->branch, part->id)) *next = '\0';
        return f_say_no(&picked->ref.by, "no_plan", next, "%s has no plan of its own to run again", part->id);
    }
    return set_aside(picked) && (f_record_put_number(picked->own, "attempt", (tries ? tries : 1) + 1) || f_say_failed(&picked->ref.by));
}
static bool replan(const struct picked *picked) {
    const struct epic_part *part = picked->part; char next[EPIC_TEXT * 2 + 200];
    if (part->state != EPIC_FAILED && part->state != EPIC_STOPPED && part->state != EPIC_WAITING && part->state != EPIC_READY) return wrong_state(picked, "planned anew");
    if (part->milestone) {
        if (f_format(next, sizeof(next), "have it reviewed again with hydra epic retry %s, or pass it with hydra epic done %s", part->id, part->id)) *next = '\0';
        return f_say_no(&picked->ref.by, "milestone", next, "%s is a milestone, which has no plan", part->id);
    }
    return now_in(picked, "replan") && set_aside(picked);
}
static bool done(const struct picked *picked) {
    const struct epic_part *part = picked->part; char next[EPIC_TEXT + 200];
    if (part->state == EPIC_DONE) return true;
    if (!epic_part_running(part)) return now_in(picked, "done");
    if (f_format(next, sizeof(next), "wait for it, or cancel it with hydra workflow cancel %s", part->run)) *next = '\0';
    return f_say_no(&picked->ref.by, "part_running", next, "%s is running", part->id);
}
struct action { const char *name, *guard; bool (*run)(const struct picked *picked); };
static int act(const struct action *action, struct f_caller *by, int argc, char **argv) {
    const char *part = "", *epic = ""; const struct f_option options[] = {{.name = "--epic", .text = &epic}, {.name = NULL}}; struct picked picked = {.ref = {.by = *by}}; bool good;
    if (!epic_words(by, &(struct epic_words){options, &part, 1, "name one part"}, argc, argv)) return 1;
    if (!*part) return epic_misused(by, "%s needs a part", action->name) ? 0 : 1;
    if (!f_by_user(by, action->guard, "do it from your own terminal")) return 1;
    good = pick(&picked, epic, part) && (picked.part || f_say_no(by, "part_not_found", picked.see, "the epic %s has no part %s", picked.ref.id, part)) && action->run(&picked) && goes_on(&picked);
    drop(&picked);
    return good ? 0 : 1;
}
int epic_retry(struct f_caller *by, int argc, char **argv) { return act(&(struct action){"retry", "retry a part of an epic", retry}, by, argc, argv); }
int epic_replan(struct f_caller *by, int argc, char **argv) { return act(&(struct action){"replan", "replan a part of an epic", replan}, by, argc, argv); }
int epic_done(struct f_caller *by, int argc, char **argv) { return act(&(struct action){"done", "call a part of an epic done", done}, by, argc, argv); }

/* --- decide --- */

int epic_decision(struct f_caller *by, int argc, char **argv) {
    const char *text = "", *epic = "", *wrong; const struct f_option options[] = {{.name = "--epic", .text = &epic}, {.name = NULL}}; struct epic_ref ref = {.by = *by};
    if (!epic_words(by, &(struct epic_words){options, &text, 1, "give the decision as one argument, in quotes"}, argc, argv)) return 1;
    if (!*text) return epic_misused(by, "decide needs the decision, in quotes") ? 0 : 1;
    if (!f_by_user(by, "decide for an epic", "do it from your own terminal") || !epic_meant(&ref, epic) || !epic_lock(&ref, "note a decision")) return 1;
    wrong = epic_decide(ref.directory, text);
    epic_unlock(&ref);
    if (wrong) return f_say_no(by, "invalid_decision", "a decision is one line of at most 300 bytes; see hydra epic notes", "%s", wrong) ? 0 : 1;
    printf("Noted for the epic %s. The parts that start from now on hear it.\n", ref.id);
    return 0;
}

/* --- steer: the verdict of the review at a milestone --- */

static bool is_set(const char *name) { const char *value = getenv(name); return value && *value; }
/* Of the agents, only the one that reviews this milestone gives its verdict,
 * and only once: after "off course" the user decides. */
static bool may_judge(const struct picked *picked) {
    const struct f_caller *by = &picked->ref.by; const struct epic_part *part = picked->part; const char *head = getenv("HYDRA_HEAD_ID"), *allowed = getenv("HYDRA_PLAN_ALLOW_AGENT");
    if ((!is_set("HYDRA_HEAD_ID") && !is_set("HYDRA_INSTANCE_ID") && !is_set("HYDRA_WORKFLOW_STEP")) || (allowed && !strcmp(allowed, "1"))) return true;
    if (!head || !*head || strcmp(head, part->head)) return f_say_no(by, "agent_environment", "the reviewing agent or the user gives it", "refusing a verdict on the milestone %s from an agent that does not review it", part->id);
    return part->state != EPIC_FAILED ||
        f_say_no(by, "agent_environment", "the user passes it with hydra epic done, or has it reviewed again with hydra epic retry", "the review of the milestone %s found the epic off course, so the user decides", part->id);
}
static bool takes_verdict(const struct picked *picked, const char *name) {
    const struct epic_part *part = picked->part;
    if (!part || !part->milestone) return f_say_no(&picked->ref.by, "not_a_milestone", picked->see, "the epic %s has no milestone %s", picked->ref.id, name);
    if (!may_judge(picked)) return false;
    return part->state == EPIC_PLANNING || part->state == EPIC_STOPPED || part->state == EPIC_FAILED ||
        f_say_no(&picked->ref.by, "part_state", picked->see, "the milestone %s is %s, so it takes no verdict now", part->id, epic_state_name(part->state));
}
static bool judged(const struct picked *picked, bool on, const char *verdict) {
    const struct epic_ref *ref = &picked->ref; const char *part = picked->part->id, *wrong;
    if (!epic_lock(ref, "note the verdict of a review")) return false;
    wrong = epic_steer(ref->directory, part, on, verdict);
    epic_unlock(ref);
    if (wrong) return f_say_no(&ref->by, "invalid_verdict", "a verdict has 1 to 2000 bytes of text", "%s", wrong);
    if (on) {
        printf("Noted: the epic %s is on course at %s. The parts that need this milestone can start.\n", ref->id, part);
        epic_tell_owner(ref, "Hydra: the review at the milestone %s of the epic %s found it on course; hydra epic notes %s shows what it said. Tell the user.", part, ref->id, ref->id);
    } else {
        printf("Noted: the epic %s is off course at %s. The parts that need this milestone wait for the user.\n", ref->id, part);
        epic_tell_owner(ref, "Hydra: the review at the milestone %s of the epic %s found it off course, and the parts that need the milestone wait. hydra epic status %s shows why. Tell the user, who decides; do not change the epic yourself.", part, ref->id, ref->id);
    }
    /* The verdict comes from an agent's head, which ends; the epic goes on. */
    epic_detached(&ref->by, (const char *const[]){"epic", "--advance", ref->id, "-", NULL});
    return true;
}
int epic_verdict_give(struct f_caller *by, int argc, char **argv) {
    const char *part = "", *epic = "", *on = NULL, *off = NULL; struct picked picked = {.ref = {.by = *by}}; bool good;
    const struct f_option options[] = {{.name = "--epic", .text = &epic}, {.name = "--on-course", .text = &on}, {.name = "--off-course", .text = &off}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, &part, 1, "name one milestone"}, argc, argv)) return 1;
    if (on && off) return epic_misused(by, "give one verdict, --on-course or --off-course, with its text in quotes") ? 0 : 1;
    if (!*part || (!on && !off)) return epic_misused(by, "steer needs a milestone and --on-course or --off-course with its text") ? 0 : 1;
    good = pick(&picked, epic, part) && takes_verdict(&picked, part) && judged(&picked, on != NULL, on ? on : off);
    drop(&picked);
    return good ? 0 : 1;
}
