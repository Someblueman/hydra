#ifndef HYDRA_FLEET_GATE_GATE_H
#define HYDRA_FLEET_GATE_GATE_H
#include "fleet/claims/claims.h"
#include "fleet/fleet.h"
#include "hydra_text.h"

/* A gate is a command that has to pass in a head's worktree before its work is
 * used. heads/<head>/gates/<name> holds its runs, how the latest one ended, on
 * which commit and content, and who approved it. */

/* What a worktree holds: the tree that a commit of all its files, untracked
 * ones too but not ignored ones, would have, and the same for each checked out
 * submodule. */
#define GATE_DIGEST 72
HYDRA_MUST_USE bool worktree_digest(const char *tree, char digest[GATE_DIGEST]);

/* A command that relies on a gate holds it, so that nobody runs or approves it
 * meanwhile. Says why not. */
HYDRA_MUST_USE bool gate_hold(const struct subject *subject, const char *name, const char *operation);
void gate_let_go(const struct subject *subject, const char *name);
/* Whether its latest run passed on what the worktree holds now, and somebody
 * approved that run. */
bool gate_approved(const struct subject *subject, const char *name);

int gate_command(int argc, char **argv);
#endif
