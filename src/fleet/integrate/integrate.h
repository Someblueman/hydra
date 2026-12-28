#ifndef HYDRA_FLEET_INTEGRATE_INTEGRATE_H
#define HYDRA_FLEET_INTEGRATE_INTEGRATE_H
#include "fleet/land/merge.h"

/* hydra integrate: the results of several heads are merged one after the other
 * in a worktree of their own and checked there. Only an approved result moves
 * the target branch. The report, integrations/<run> of the project, says all
 * that a later command needs: nothing is worked out again from the heads. */

/* --- candidates.c --- */

/* A head's result, or that of a task from another host (head "remote_head_…",
 * branch its ref). */
struct candidate { char *head, *branch, *commit, *base; };
struct candidates { struct candidate *rows; size_t count; };
/* Those of a finished workflow run, a group, or "task:<collection>"; all of
 * them have to be ready. by->records is the project's directory. */
HYDRA_MUST_USE bool candidates_select(struct candidates *found, const struct f_caller *by, const char *selector);
/* As saved: a tab between the four, a line for each. */
HYDRA_MUST_USE bool candidates_load(struct candidates *found, const char *report);
/* As text, to free. */
char *candidates_text(const struct candidates *candidates);
void candidates_free(struct candidates *candidates);
/* Whether the head is still at the commit. */
bool candidate_current(const struct f_caller *by, const struct candidate *candidate);

/* --- a run --- */

struct request { const char *selector, *base, *target; bool train, execute, preview; struct f_names gates; };
/* What the names of a request stand for now. */
struct bound { char base[COMMIT], target_ref[256], target[COMMIT]; };
HYDRA_MUST_USE bool bound_find(struct bound *bound, const struct f_caller *by, const struct request *request);

int integrate_preview(const struct f_caller *by, const struct request *request);

/* An integration by its report. */
struct integration { struct f_caller by; char run[64], report[F_PATH], worktree[F_PATH], target_ref[256], target[COMMIT]; bool train; };
/* Finds it; says when there is none. */
HYDRA_MUST_USE bool integration_open(struct integration *integration, const struct f_caller *by, const char *run);
/* The lock of the project's target branches; says when it is held. */
HYDRA_MUST_USE bool integration_lock(const struct f_caller *by, const char *operation);
void integration_unlock(const struct f_caller *by);
/* Whether the lists it was made from are as they were. */
bool lists_unchanged(const struct integration *integration);
/* Whether the target branch is where it was. */
bool target_unmoved(const struct integration *integration);
void failure_record(const struct integration *integration, const char *state, const char *class, const char *candidate, const char *gate, const char *next);

/* --- assemble.c: the merges and gates; the caller holds the lock --- */

int integrate_execute(const struct f_caller *by, const struct request *request);
/* From where the report says it stopped. */
int assembly_go_on(const struct integration *integration);

/* --- follow.c: status, cancel, resume, approve, promote, cleanup --- */

int integrate_follow(const struct f_caller *by, int argc, char **argv);

int integrate_command(int argc, char **argv);
#endif
