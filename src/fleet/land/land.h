#ifndef HYDRA_FLEET_LAND_LAND_H
#define HYDRA_FLEET_LAND_LAND_H
#include "fleet/land/merge.h"

/* hydra land and sync: what a head did goes into the branch of the user's
 * checkout, or a ref into the head. Never a push. */

int land_command(int argc, char **argv);
int sync_command(int argc, char **argv);
/* hydra context: an explicit selection of a head's work for another agent. */
int context_command(int argc, char **argv);
/* For the epics, which are still shell (lib/epic.sh, lib/cmd_epic.sh):
 *   part <branch> <worktree>       a part's verified result into the epic
 *   inner <branch> <commit> <worktree> <into> <message> <next>
 *                                  an epic into the one it is a part of
 *   epic <epic directory> <commit> <checkout> <into> <worktree> <keep> <open>
 *                                  an epic into the user's checkout
 *   retire <branch>                an inner epic's head */
int land_epic_command(int argc, char **argv);

/* --- result.c: the commit that a plan run verified --- */

/* Both locks of a landing; says who has one. */
HYDRA_MUST_USE bool land_lock(const struct subject *subject);
void land_unlock(const struct subject *subject);
/* One landing: commit of a head, onto the branch into in the checkout target.
 * next is what to do about a conflict. */
struct landing { struct subject subject; char commit[COMMIT], target[F_PATH], into[256]; const char *message, *next; };
/* Whether the checkout is on that branch without changes and the head's branch
 * still at the commit; says why not. */
HYDRA_MUST_USE bool land_possible(const struct landing *landing);
/* Asks on a terminal; what says where the commit comes from. */
HYDRA_MUST_USE bool land_confirmed(const struct landing *landing, const char *what);
/* The caller holds the locks. */
HYDRA_MUST_USE bool land_merge(const struct landing *landing);
/* Saves "<commit> <branch> <merge commit>" as directory/landed. */
void land_record(const struct landing *landing, const char *directory);
/* hydra land without --gate; epic is the worktree of an epic, or NULL. */
struct land_how { const char *into, *epic; bool simulate, keep; };
int land_result(const char *branch, const struct land_how *how);

/* --- retire.c --- */

/* The run that created the branch, the latest one; "" when there is none. */
void run_of_branch(const char *records, const char *branch, char run[F_PATH]);
/* Removes a head whose work has landed, keeping its branch, unless its worktree
 * holds something that is not on the branch. Says what it did. */
void head_retire(const struct subject *subject, bool keep);
/* The same for the heads that a run merged into the landed one. */
void heads_retire(const struct subject *subject, const char *run, bool keep);
#endif
