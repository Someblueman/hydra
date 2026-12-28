#ifndef HYDRA_PLAN_REVIEW_H
#define HYDRA_PLAN_REVIEW_H
#include "fleet/plan/plan.h"

/* The bytes kept of what a reviewer wrote. */
#define PLAN_REVIEW_TEXT 32768U

/* A step in which another agent reviews one commit, and the step that asks the
 * user unless that review approves. */
bool plan_review_step(json_object *step);
bool plan_review_gate(json_object *step);
void plan_review_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors);
/* Checks policy.review, the profile that has to review what lands. */
void plan_review_required(json_object *plan, json_object *policy, json_object *errors);
/* "approve", "reject" or "none", with the review's first line in reason. */
const char *plan_review_verdict(const char *text, char *reason, size_t size);
/* The verdict a review step recorded, owned by the caller, or NULL. */
json_object *plan_review_read(const char *run, const char *step);
/* Turns what the reviewer of a review step wrote into its outputs review and
 * verdict. status is the reviewer's exit status. */
bool plan_review_record(const char *run, const char *project, const char *step, const char *attempt, int status);
/* What a gate asks the user about the commit its head is on, in text, or, when
 * the run may go on without an answer, the event that says why. False when the
 * step has no question or its review was not recorded. */
bool plan_question_ask(const char *run, const char *step, const char *commit, const char *worktree, char text[PLAN_QUESTION_LIMIT + 1], bool *asks);
#endif
