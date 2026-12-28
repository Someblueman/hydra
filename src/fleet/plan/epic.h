#ifndef HYDRA_EPIC_H
#define HYDRA_EPIC_H
#include "fleet/plan/plan.h"

/* An epic: a goal and the parts that lead to it, a graph of plans. A part
 * carries its short plan, which the user approves with the epic, or only an
 * objective: then an agent plans it with the user when its turn comes. needs
 * say which parts have to be on the epic's branch before a part starts; the
 * others run side by side. */
#define EPIC_FORM "epic-1"
#define EPIC_PARTS 63U
#define EPIC_GOAL_LIMIT 2000U
#define EPIC_OBJECTIVE_LIMIT 4000U
/* Together they name a part's worker branch, which is a plan ID. */
#define EPIC_ID_LIMIT 24U
#define EPIC_PART_LIMIT 32U
#define EPIC_TEXT 256
/* done_when: what the goal itself has to pass. Each criterion carries a
 * command, which Hydra runs on the epic's branch after every merge. */
#define EPIC_CRITERIA 32U
#define EPIC_CRITERION_LIMIT 400U
#define EPIC_CHECK_SECONDS 600
/* How often Hydra may try a failed part again by itself, at most, and after
 * how many seconds without a sign of life a run counts as stalled. */
#define EPIC_RETRIES 3
#define EPIC_STALL_SECONDS 300
/* In a measurement's records: done_when as it was measured. No criterion can
 * have this name. */
#define EPIC_MEASURED_CRITERIA ".criteria"

enum epic_state {
    EPIC_WAITING,  /* a part it needs is not on the epic's branch yet */
    EPIC_READY,    /* nothing holds it back */
    EPIC_PLANNING, /* its agent plans it with the user */
    EPIC_PROPOSED, /* that plan waits for the user's approval */
    EPIC_STOPPED,  /* its planning head was stopped */
    EPIC_RUNNING, EPIC_ASKING, EPIC_FAILED,
    EPIC_MERGING,  /* its plan succeeded; the result is not on the branch */
    EPIC_CONFLICT, /* and could not be merged there */
    EPIC_DONE      /* on the epic's branch, or the user says it is done */
};
struct epic_part {
    const char *id, *objective; /* borrowed from the epic's document */
    bool planned;               /* carries its plan, which the user did not set aside */
    bool milestone;             /* no work of its own: an agent reviews the epic here */
    bool stalled;               /* its run is under way and its driver gave no sign of life for a while */
    long quiet;                 /* for that many seconds, when stalled */
    enum epic_state state;
    /* The computer its plan names, and the one its latest run is on; "" for
     * this one. */
    char wish[EPIC_TEXT], host[EPIC_TEXT];
    char head[EPIC_TEXT], branch[EPIC_TEXT], launch[EPIC_TEXT], run[EPIC_TEXT], worker[EPIC_TEXT], retried[EPIC_TEXT], problem[1024];
    char held[EPIC_TEXT];       /* why the plan its agent published does not start without the user; "" when it may */
    char child[EPIC_TEXT];      /* the epic its planning agent published for it in place of a plan; "" when none */
};
enum epic_verdict { EPIC_UNMEASURED, EPIC_PASS, EPIC_FAIL };
struct epic_criterion {
    const char *id, *text; /* borrowed from the epic's document */
    json_object *run;      /* its command, borrowed */
    enum epic_verdict verdict;
    bool fell;             /* it passed in the measurement before this one */
    char detail[EPIC_TEXT]; /* why it failed, such as "exit 2" */
};
struct epic {
    json_object *document, *parts;
    const char *id, *goal;
    struct epic_part part[EPIC_PARTS];
    /* Part indices, each after the parts it needs. */
    size_t order[PLAN_STEPS], count, done;
    /* The goal's criteria as they were last measured: on the commit measured,
     * which is the epic's branch as it is now when current. */
    struct epic_criterion criterion[EPIC_CRITERIA];
    size_t criteria, passing;
    char measured[65], records[F_PATH];
    bool current;
    /* Plans that may start without the user: how many the user allowed, and
     * how many of those are left. */
    long plans, plans_left;
};

/* The epic a draft stands for with every optional member written out,
 * caller-owned, or NULL with diagnostics. */
json_object *epic_normal(json_object *draft, json_object *errors);
/* The parts with each one that has "each" written out as its copies,
 * caller-owned. */
json_object *epic_fan_out(json_object *parts, json_object *errors);
/* The plan of a part as it is compiled: named after the epic and the part, and
 * from the second attempt on with new branches. Caller-owned; NULL without one. */
json_object *epic_part_plan(json_object *epic, const char *part, int64_t attempt);
/* Reads name (approved.json or draft.json) in project/epics/id and works out
 * the state of each part from its records, the project's heads and runs, and
 * the HEAD of the epic's worktree. */
bool epic_load(struct epic *epic, const char *project, const char *id, const char *name, const char *worktree);
void epic_free(struct epic *epic);
const char *epic_state_name(enum epic_state state);
/* The seconds a criterion's command may take. */
int64_t epic_criterion_seconds(json_object *criterion);
/* Checks draft's done_when and adds it to out in its kept form; nothing when
 * the draft has none. */
void epic_criteria_normal(json_object *draft, json_object *out, json_object *errors);
/* The commands of a standing goal (hydra goal): epic-standing-read, -event,
 * -rows and -json. */
json_object *epic_standing_cli(int argc, char **argv);
/* The needs of part i that are not done, joined by commas; "" when none. */
void epic_missing(const struct epic *epic, size_t i, char *out, size_t size);
/* epic-<name> commands of hydra-fleet workflow-plan. */
json_object *epic_cli(int argc, char **argv);
/* Adds to an agent step's instructions in a part's plan what the epic knows:
 * its goal and criteria, what the parts this one needs left for it, and the
 * decisions. directory holds the epic's records; NULL when there are none. */
void epic_brief(json_object *plan, json_object *epic, const char *directory, const char *part);
/* The plan in a file as epic_brief completes it for the part of the epic with
 * these records; NULL when it is no plan of such a part. */
json_object *epic_briefed(const char *plan, const char *directory, const char *part);
struct hydra_text;
/* The criteria, handoffs and decisions alone, for the agent that plans a part. */
void epic_notes_add(struct hydra_text *out, json_object *epic, const char *directory, const char *part);
/* epic-handoff, epic-decide and epic-notes. */
json_object *epic_notes_cli(int argc, char **argv);
/* epic-recover. */
json_object *epic_recover_cli(int argc, char **argv);
/* epic-kind, epic-review-prompt and epic-steer. */
json_object *epic_steer_cli(int argc, char **argv);
/* epic-alone and epic-alone-took. */
json_object *epic_envelope_cli(int argc, char **argv);
/* How many plans the user lets start without them in the epic whose records
 * directory holds, and how many of those are left. */
long epic_plans_allowed(const char *directory);
long epic_plans_left(const char *directory);
/* Why the draft in planning was held back for the part whose records are in
 * own; "" when it was not. */
void epic_held(const char *own, const char *planning, char *out, size_t size);
/* epic-criteria, epic-tools and epic-measure. */
json_object *epic_goal_cli(int argc, char **argv);
#endif
