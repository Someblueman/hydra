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
    char project[F_PATH], directory[F_PATH], tree[F_PATH]; /* the records of the project and the epic, and its worktree */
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
/* The needs of part i that are not done, joined by commas; "" when none. */
void epic_missing(const struct epic *epic, size_t i, char *out, size_t size);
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
/* Takes errors: an answer with them as its diagnostics, or NULL without any. */
json_object *epic_refused(json_object *errors);
/* The draft in a file as epic_normal has it; NULL and the answer that says
 * what is wrong with it. */
json_object *epic_draft(const char *file, json_object **refused);
/* An answer that names the parts that started and are no longer in the epic,
 * or NULL. */
json_object *epic_dropped(json_object *epic, char *const started[], size_t count);

/* --- epic_show.c: an epic in words --- */

/* Text an agent wrote, on one line of at most limit bytes. */
void epic_line(const char *text, size_t limit);
void epic_heading(json_object *part);
void epic_status(const struct epic *epic);
json_object *epic_json(const struct epic *epic);
/* The rows of the control centre: E the epic, P a part, G and C its goal. */
void epic_page(const struct epic *epic, const char *state, const char *owner, const char *branch);
/* The first instruction, to free, of the agent that plans a part, that divides
 * a goal into an epic, or that reviews the epic at a milestone. */
char *epic_planner_prompt(const struct epic *epic, size_t at, const char *branch, const char *profile);
char *epic_divider_prompt(const char *branch, const char *checkout, const char *goal);
char *epic_reviewer_prompt(const struct epic *epic, size_t at);

/* --- what the parts leave for each other --- */

/* Keeps what a part that was merged leaves; before is the commit the branch
 * was at, or "-". */
bool epic_handoff(const struct epic *epic, const char *part, const char *before);
/* A decision of the user, which every part that starts later hears. NULL, or
 * what is wrong with it. */
const char *epic_decide(const char *directory, const char *decision);
/* The decisions and what each merged part left. */
bool epic_notes_print(const char *directory, json_object *epic);
/* The verdict of a review. NULL, or what is wrong with it. */
const char *epic_steer(const char *directory, const char *part, bool on, const char *verdict);

/* --- epic_recover.c --- */

enum epic_recovery { EPIC_AGAIN, EPIC_AGAIN_AFTER_CONFLICT, EPIC_PLANNED_ANEW, EPIC_STALLED };
typedef void (*epic_told)(void *context, enum epic_recovery kind, const struct epic_part *part, long tried, long allowed, const char *why);
/* Starts failed parts over as far as the user allows, and tells each thing
 * done, and once that a run stopped moving. */
void epic_recover(const struct epic *epic, long retries, epic_told tell, void *context);

/* --- epic_envelope.c: plans that start without the user --- */

/* How many plans the user lets start without them in the epic whose records
 * directory holds, and how many of those are left. */
long epic_plans_allowed(const char *directory);
long epic_plans_left(const char *directory);
/* Why the draft in planning was held back for the part whose records are in
 * own; "" when it was not. */
void epic_held(const char *own, const char *planning, char *out, size_t size);
enum epic_alone { EPIC_ALONE_NOT, EPIC_ALONE_STARTS, EPIC_ALONE_HELD };
/* Whether the draft in file may start alone; passes says that the policy
 * allows it. HELD, with why, the first time that it may not. */
enum epic_alone epic_alone(const char *directory, const char *part, const char *file, bool passes, const char **why);
/* Counts one that did. */
bool epic_alone_took(const char *directory, const char *part, const char *file);

/* --- epic_goal.c: the criteria --- */

void epic_criteria_print(json_object *epic);
/* An answer that names the commands the plan policy does not allow, or NULL. */
json_object *epic_criteria_refused(json_object *epic, json_object *policy);
/* Changes into tree, a checkout of the commit measured, runs every criterion's
 * command there and writes records/<id> ("pass", or "fail" and why),
 * records/<id>.log and, first, the criteria measured. True when all ran. */
bool epic_criteria_run(json_object *epic, const char *tree, const char *records);

/* --- epic_standing.c: a standing goal --- */

struct standing { json_object *document, *list; const char *goal; size_t count; };
/* A measurement; records is "" before the first one. */
struct standing_measured { char commit[65], branch[256], records[F_PATH]; int64_t time; };
/* The goal in a file as it is kept, or the answer that says what is wrong. */
json_object *standing_read(const char *file, json_object **kept);
bool standing_open(struct standing *goal, const char *file);
void standing_close(struct standing *goal);
size_t standing_passing(const struct standing *goal, const char *records);
void standing_print(const struct standing *goal, const char *records);
json_object *standing_json(const struct standing *goal, const struct standing_measured *at, const char *name, const char *every);
/* The event for hydra wake, on a line to free; NULL when the goal holds. */
bool standing_event(const struct standing *goal, const struct standing_measured *at, const char *name, char **line);
#endif
