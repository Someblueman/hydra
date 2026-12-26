#ifndef HYDRA_PLAN_PROTECT_H
#define HYDRA_PLAN_PROTECT_H
#include "fleet/plan/plan.h"

/* The paths a policy or a gate may name, and the bytes of each. */
#define PLAN_PROTECT_PATHS 32U
#define PLAN_PROTECT_LENGTH 200U

/* A step that asks the user when the work changes a protected path. */
bool plan_protect_gate(json_object *step);
/* A list of 1 to PLAN_PROTECT_PATHS distinct paths or patterns. */
bool plan_protect_paths(json_object *paths);
/* Checks policy.protected: what lands passed a gate for all of its paths. */
void plan_protect_required(json_object *plan, json_object *policy, json_object *errors);
/* What the gate asks about the changes between base and commit in the Git
 * worktree: 1 with the question, 0 when they touch no protected path and -1
 * when that cannot be told. */
int plan_protect_question(json_object *step, const char *worktree, const char *base, const char *commit, char *out, size_t size);
#endif
