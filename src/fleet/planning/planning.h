#ifndef HYDRA_FLEET_PLANNING_H
#define HYDRA_FLEET_PLANNING_H
#include "fleet/launch/launch.h"
#include "fleet/support/caller.h"

/* hydra plan: an agent proposes a short plan, the user reviews and approves it,
 * follows the run and reviews its result. Hydra finds the proposal, compiles it
 * afresh against the project's plan policy and binds the approval to the exact
 * revision it showed. hydra workflow plan has the same steps one by one. */

/* --- draft.c: what an agent proposed, compiled --- */

/* scratch is a private directory beside the draft and has compiled.json. plan
 * is what was compiled: the draft, or for a part of an epic a copy that says
 * what the other parts did. */
struct draft {
    struct plan_head head; int64_t revision;
    char branch[512], root[F_PATH], scratch[F_PATH], plan[F_PATH], compiled[F_PATH];
    char proposed[65], digest[65];   /* of draft.json and of the compiled plan */
};
/* The head that name means: the current one, or the only one with a proposal,
 * when it is "". */
HYDRA_MUST_USE bool draft_find(struct draft *draft, const struct f_caller *by, const char *name);
/* Says what is wrong with a plan that cannot be approved. Close either way. */
HYDRA_MUST_USE bool draft_open(struct draft *draft, const struct f_caller *by);
void draft_close(struct draft *draft);
/* Whether the head still proposes what was compiled. */
bool draft_current(const struct draft *draft);

/* --- the actions: each takes the words after its name --- */

int plan_show(const struct f_caller *by, int argc, char **argv);
int plan_approve(const struct f_caller *by, int argc, char **argv);
int plan_decide(const struct f_caller *by, int argc, char **argv);
int plan_policy(const struct f_caller *by, int argc, char **argv);
int plan_command(int argc, char **argv);
/* plan-draft <head>, for epics, which are still shell: opens the draft and
 * prints its scratch directory, digest, root and plan on a line each. The
 * caller removes the directory. */
int plan_draft_command(int argc, char **argv);

/* The one word that is no option; "" without one. False for a second one. */
HYDRA_MUST_USE bool plan_one_name(const struct f_caller *by, const char **name, const char *word, const char *what);
/* An operation of plan_cli, with its answer printed. */
int plan_operation(char *const words[]);

/* hydra workflow plan, apart from run, which becomes the driver of a run. */
int workflow_plan_command(int argc, char **argv);
/* decision record|list|show: which of several plans was chosen, and why. */
int planning_decision(const struct f_caller *by, int argc, char **argv);
/* expand: another round for a plan that ran. */
int planning_expand(const struct f_caller *by, int argc, char **argv);
/* Makes a hidden directory in directory, for the head whose lock is held. */
HYDRA_MUST_USE bool plan_scratch(const char *directory, const char *name, char scratch[F_PATH]);
#endif
