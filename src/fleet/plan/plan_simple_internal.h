#ifndef HYDRA_FLEET_PLAN_PLAN_SIMPLE_INTERNAL_H
#define HYDRA_FLEET_PLAN_PLAN_SIMPLE_INTERNAL_H
#include "fleet/plan/plan.h"
#include "fleet/support/json.h"
#include <stdbool.h>

/* What the parts of the short plan form share (plan_simple.c,
 * plan_simple_rules.c and plan_simple_expand.c). */

/* The short plan form ("plan": "simple-1") an agent can write without the full
 * schema: an objective, agent and command steps, and what counts as done. Steps
 * run on the worker branch, or on branches of their own, side by side, which a
 * merge step brings together on the worker branch. It is
 * lowered into an ordinary schema 1 plan before validation, so the digest,
 * admission, runtime, evidence and review all work on that plan. Lowering is a
 * pure function of the draft and the policy's envelope. */

#define SIMPLE_SPAWN "spawn-worker"
#define SIMPLE_AGENT_TIMEOUT 1800
#define SIMPLE_RUN_TIMEOUT 600
#define SIMPLE_MERGE_TIMEOUT 300
#define SIMPLE_REVIEW_TIMEOUT 900
#define SIMPLE_PUSH_TIMEOUT 300
#define SIMPLE_CHECKS_TIMEOUT 1800
/* The review that the plan policy requires, when the plan has none. */
#define SIMPLE_REQUIRED_REVIEW "final-review"
#define SIMPLE_PROTECTED "protected-paths"
#define SIMPLE_REQUIRED_TEXT "Review the whole change against the objective."
/* Side by side at most, unless the policy allows fewer or is not known. */
#define SIMPLE_PARALLEL 2

struct simple {
    json_object *draft, *policy, *errors, *steps, *done;
    char id[65], worker[65], profile[65];
    size_t count;
    /* Branch 0 is the worker branch; the others are the steps' own. */
    const char *branches[PLAN_STEPS + 1];
    size_t branch_count, branch[PLAN_STEPS];
    bool reach[PLAN_STEPS][PLAN_STEPS];
    int subject[PLAN_STEPS];
    bool check[PLAN_STEPS];
};

json_object *simple_texts(const char *first, const char *second);
void simple_add_review(struct simple *s, json_object *review);
bool simple_agent_at(struct simple *s, size_t i);
int simple_earlier_step(struct simple *s, size_t before, const char *id);
int simple_default_need(struct simple *s, size_t i);
bool simple_has(struct simple *s, size_t i, const char *kind);
bool simple_review_at(struct simple *s, size_t i);
bool simple_sends_at(struct simple *s, size_t i);
bool simple_asks_at(struct simple *s, size_t i);
json_object *simple_merge_list(struct simple *s, size_t i);
size_t simple_merge_count(json_object *merge);
bool simple_step(struct simple *s, size_t i);
bool simple_branches_joined(struct simple *s);
void simple_subjects(struct simple *s);
bool simple_done(struct simple *s);
bool simple_reviews_commit(struct simple *s);
json_object *simple_every_step(struct simple *s);
bool simple_add_protected(struct simple *s);
bool simple_add_required(struct simple *s);
bool simple_agents_checked(struct simple *s);
int64_t simple_parallel_steps(struct simple *s);
json_object *simple_branch_writes(const char *branch);
json_object *simple_lowered_plan(struct simple *s);
bool simple_read_steps(struct simple *s);

#endif
