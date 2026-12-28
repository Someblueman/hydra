#ifndef HYDRA_PLAN_ROUNDS_H
#define HYDRA_PLAN_ROUNDS_H
#include "fleet/plan/plan.h"

/* How often rejected work may go back to its author. */
#define PLAN_ROUNDS 5
#define PLAN_ROUNDS_DEFAULT 1

/* The facts about a short plan's steps that writing out its rounds needs. */
struct plan_rounds {
    json_object *steps, *done;     /* the drafts; done_when, whose checks are renamed */
    bool (*reach)[PLAN_STEPS];     /* reach[i][j]: step i waits for step j */
    const size_t *branch;          /* the branch of each step */
    size_t review;                 /* the review whose rounds are written out */
    int subject;                   /* the step whose commit it looks at */
    const char *author;            /* the profile that fixes the work */
};
/* A list of drafts in which the review's rounds are steps of their own: a fix,
 * the commands between the work and the review again, and the review again. */
json_object *plan_rounds_expand(const struct plan_rounds *r);
/* policy.rounds, or the default. */
int64_t plan_rounds_allowed(json_object *policy);
bool plan_rounds_number(json_object *value);

/* Checks the arguments fixes and repeats of a plan's exec steps. */
bool plan_rounds_recipe(json_object *args);
void plan_rounds_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors);
/* What a step has to do about the commit: PLAN_ROUND_SKIP with why, the earlier
 * step and its result file when a fix or a repeated step has nothing to do;
 * RUN for a step that is neither. */
enum plan_turn { PLAN_ROUND_RUN, PLAN_ROUND_FIX, PLAN_ROUND_AGAIN, PLAN_ROUND_SKIP };
struct plan_round { enum plan_turn turn; char why[128], source[80], result[256]; };
/* False when the run has no such step. */
bool plan_round(const char *run, const char *step, const char *commit, struct plan_round *round);
/* The review whose verdict a gate reads, to free; NULL when it reads none. */
char *plan_judged_review(const char *run, const char *gate);
/* policy-rounds <policy.json> <0 to 5>: the edited policy. */
json_object *plan_policy_rounds_cli(int argc, char **argv);
#endif
