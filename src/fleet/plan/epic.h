#ifndef HYDRA_EPIC_H
#define HYDRA_EPIC_H
#include "fleet/plan/plan.h"

/* An epic: a goal and the parts that lead to it, a graph of plans. A part
 * carries its short plan, which the user approves with the epic, or only an
 * objective: then an agent plans it with the user when its turn comes. needs
 * say which parts have to be on the epic's branch before a part starts; the
 * others run side by side. */
#define EPIC_FORM "epic-1"
#define EPIC_PARTS 32U
#define EPIC_GOAL_LIMIT 2000U
#define EPIC_OBJECTIVE_LIMIT 4000U
/* Together they name a part's worker branch, which is a plan ID. */
#define EPIC_ID_LIMIT 24U
#define EPIC_PART_LIMIT 32U
#define EPIC_TEXT 256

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
    enum epic_state state;
    /* The computer its plan names, and the one its latest run is on; "" for
     * this one. */
    char wish[EPIC_TEXT], host[EPIC_TEXT];
    char head[EPIC_TEXT], branch[EPIC_TEXT], launch[EPIC_TEXT], run[EPIC_TEXT], worker[EPIC_TEXT], retried[EPIC_TEXT], problem[1024];
};
struct epic {
    json_object *document, *parts;
    const char *id, *goal;
    struct epic_part part[EPIC_PARTS];
    /* Part indices, each after the parts it needs. */
    size_t order[PLAN_STEPS], count, done;
};

/* The epic a draft stands for with every optional member written out,
 * caller-owned, or NULL with diagnostics. */
json_object *epic_normal(json_object *draft, json_object *errors);
/* The plan of a part as it is compiled: named after the epic and the part, and
 * from the second attempt on with new branches. Caller-owned; NULL without one. */
json_object *epic_part_plan(json_object *epic, const char *part, int64_t attempt);
/* Reads name (approved.json or draft.json) in project/epics/id and works out
 * the state of each part from its records, the project's heads and runs, and
 * the HEAD of the epic's worktree. */
bool epic_load(struct epic *epic, const char *project, const char *id, const char *name, const char *worktree);
void epic_free(struct epic *epic);
const char *epic_state_name(enum epic_state state);
/* The needs of part i that are not done, joined by commas; "" when none. */
void epic_missing(const struct epic *epic, size_t i, char *out, size_t size);
/* epic-<name> commands of hydra-fleet workflow-plan. */
json_object *epic_cli(int argc, char **argv);
#endif
