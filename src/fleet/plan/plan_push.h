#ifndef HYDRA_PLAN_PUSH_H
#define HYDRA_PLAN_PUSH_H
#include "fleet/plan/plan.h"

#define PLAN_PUSH_REMOTE "origin"
#define PLAN_PUSH_BRANCH 200U
/* The first words of the projected argv of these steps, which Hydra runs. */
#define PLAN_PUSH_COMMAND "hydra-plan-push"
#define PLAN_CHECKS_COMMAND "hydra-plan-checks"

/* A step that pushes the plan's result, a step that waits for the checks of
 * the pushed commit, and the gate that asks the user unless they are green. */
bool plan_push_step(json_object *step);
bool plan_checks_step(json_object *step);
bool plan_checks_gate(json_object *step);
/* A branch name as Git takes it, or with pattern one that may end in *. */
bool plan_push_branch(const char *text, bool pattern);
bool plan_push_recipe(json_object *args, const char *role, json_object *writes);
void plan_push_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors);
/* Checks policy.push: the remote branches that plans may push to. */
void plan_push_allowed(json_object *plan, json_object *policy, json_object *errors);
/* Binds the address of the remote into the compiled plan, so that the plan
 * the user approves names it. */
bool plan_push_bind(json_object *plan, const char *source, json_object *compiled, json_object *errors);
/* The host and "owner/name" of a repository's address. */
bool plan_push_repository(const char *url, char *host, size_t host_size, char *name, size_t name_size);
/* 1 with the question a checks gate asks about the commit, 0 when its checks
 * are green and -1 when they were not recorded. */
int plan_checks_question(const char *run, json_object *gate, const char *commit, char *out, size_t size);
/* The verdict of GitHub's answers: its suites, runs and statuses as Hydra
 * asks for them, each of which may be NULL when it could not be read. */
json_object *plan_checks_verdict(const char *commit, json_object *suites, json_object *runs, json_object *statuses);
/* What a push step recorded, owned by the caller, or NULL. */
json_object *plan_push_read(const char *run, const char *step);
/* Where a push step pushes to: host and name are "" for a repository that is
 * not on a host gh could ask. False when the remote's address is not the
 * approved one. */
struct plan_push_target { char branch[PLAN_PUSH_BRANCH + 1], host[256], name[256]; bool request; };
bool plan_push_target(const char *run, const char *step, const char *worktree, struct plan_push_target *target);
/* The output pushed of a push step, owned by the caller. number is 0 without a
 * pull request. */
struct plan_pushed { const char *commit, *url; long number; };
json_object *plan_push_record(const char *run, const char *step, const struct plan_pushed *pushed);
/* Writes the title and body of the pull request to files of these names. */
bool plan_pull_request_text(const char *run, const char *directory);
/* The host and name of the repository, and the commit, that an output pushed
 * names. False when it names no such repository; the commit is still set. */
bool plan_checks_target(const char *pushed, struct plan_push_target *target, char commit[65]);
/* Adds a page of GitHub's answer; the first starts it. False, and no answer,
 * when the page cannot be read: a part is not the answer. */
bool plan_checks_page(json_object **answer, const char *text);
/* policy-push <policy.json> <pattern|off>: the edited policy. */
json_object *plan_policy_push_cli(int argc, char **argv);
#endif
