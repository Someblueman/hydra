#ifndef HYDRA_FLEET_LAUNCH_H
#define HYDRA_FLEET_LAUNCH_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "hydra_text.h"
#include <json-c/json.h>

/* From a plan that an agent publishes to the run the user starts.
 *
 * A head keeps the draft of its agent in planning/: draft.json with assets/
 * beside it, its revision, the policy it was last looked at with, and returned
 * and feedback while the user wants changes. Publishing approves nothing.
 *
 * A launch is workflows/launches/<digest>/ of the project, named by the plan
 * that was approved. Its directory is made once, so a plan is started once; a
 * launch that ended without a run is moved aside before the user tries again.
 * The process that made it, the owner, becomes the run's driver. */

/* --- head.c: a head and what its agent published --- */

struct plan_head { struct f_head head; char instance[64], planning[F_PATH]; };
/* The head of the branch; says why there is none. */
HYDRA_MUST_USE bool plan_head_load(struct plan_head *head, const char *branch);
/* The same without a word. */
HYDRA_MUST_USE bool plan_head_find(struct plan_head *head, const char *branch);
/* Whether the draft is the revision that the user sent back. */
bool plan_head_returned(const char *planning);
/* The first line of the head's file epic, "<epic>\t<part>", to free, or NULL
 * when it plans no part of an epic. */
char *plan_head_epic(const char *directory);
/* Where the plan of such a head starts from: the worktree of the epic. */
HYDRA_MUST_USE bool plan_epic_root(const char *directory, char root[F_PATH]);
/* A part of an epic was planned: the epic may start it. */
void plan_epic_proposed(const char *directory);

/* --- policy.c: what a head's plan may do --- */

/* The policy a project begins with. */
#define PLAN_POLICY_GUIDED(tools) "{\"schema_version\":1,\"envelope\":{\"hosts\":[\"local\"],\"tools\":[\"sh\",\"git\",\"make\"" tools "],\"effects\":[\"execute\",\"worktree\"],\"writes\":[\"@spawned:*\"],\"parallelism\":2,\"timeout_seconds\":7200,\"artifact_bytes\":1048576,\"max_heads\":4,\"disk_mb\":1024,\"retry_budget\":0,\"repair_budget\":0}}"
/* The head's agent profile when a plan can name it, or "". */
void plan_head_profile(const char *directory, char profile[65]);
/* The agent the user chose for the steps that name none, or "". */
void plan_steps_profile(char profile[65]);
/* The project's policy file, which is written the first time. */
HYDRA_MUST_USE bool plan_project_policy(char file[F_PATH]);
/* Writes output/policy.json for the head; says when it cannot. */
HYDRA_MUST_USE bool plan_head_policy(const char *directory, const char *output, bool quiet);

/* --- propose.c, proposal.c --- */

/* propose <draft.json> [--branch <head>] [--asset NAME=FILE]... */
int plan_propose(int argc, char **argv);
/* What was published when the exit status is neither 0, 1 nor 2. */
enum { PROPOSE_FAILS_POLICY = 3, PROPOSE_UNCHECKED = 4 };
/* proposal <head> [--local-policy | --return <feedback>] */
int plan_proposal(int argc, char **argv);
/* Each diagnostic of an answer, "  <path>: <message>" and its recovery on a
 * line of its own; its error when it has none. */
void plan_diagnostics_print(json_object *answer, FILE *out);
/* plan-proposal <propose|proposal|guided-policy> of hydra-fleet; the last is
 * for the settings page, which is still shell. */
int plan_proposal_command(int argc, char **argv);

/* --- record.c: a launch as others see it --- */

struct launch { char digest[65], directory[F_PATH]; };
HYDRA_MUST_USE bool launch_find(struct launch *launch, const char *digest);
/* "absent", "unknown", "starting", "failed" or "finished". */
void launch_state(const struct launch *launch, char state[32]);
/* The ID of its run, or "". */
void launch_run(const struct launch *launch, char run[64]);
/* Records from the owner's log why it ended without a run. */
void launch_explain(const struct launch *launch);
/* The user may launch a plan again only after its launch ended without a run:
 * it was refused, or failed before a run was made. This moves its record to
 * <directory>.failed-*. One that is starting, broke off, or has a run stays, so
 * nothing is tried again by itself or run twice; false then. */
HYDRA_MUST_USE bool launch_move_aside(const struct launch *launch);
/* Makes the directory, once for each launch. */
HYDRA_MUST_USE bool launch_make(const struct launch *launch);
int launch_print(const char *digest);

/* --- owner.c, start.c --- */

/* owner <digest> [<head-id> <instance-id>], with the compiled plan on standard
 * input: records the launch, chooses the computer and drives the run. */
int launch_owner(int argc, char **argv);
/* What to start: the plan in the file compiled, at the checkout root. head and
 * instance name the planning conversation, or are both NULL. */
struct launch_wish { const char *digest, *compiled, *root, *head, *instance; };
/* Starts an owner that outlives this process and waits for its run. The user
 * has approved the plan. NULL and the run's ID, or an answer that says what
 * went wrong. */
json_object *launch_start(const struct launch_wish *wish, char run[64]);
/* The same, but says what went wrong. */
HYDRA_MUST_USE bool launch_begin(const struct launch_wish *wish, char run[64]);
/* plan-launch <owner|start|status> ... of hydra-fleet. */
int launch_command(int argc, char **argv);
#endif
