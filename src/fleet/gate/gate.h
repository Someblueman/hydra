#ifndef HYDRA_FLEET_GATE_GATE_H
#define HYDRA_FLEET_GATE_GATE_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* A gate is a command that has to pass in a head's worktree before its work is
 * used. heads/<head>/gates/<name> holds its runs, how the latest one ended, on
 * which commit and content, and who approved it. */

/* What a worktree holds: the tree that a commit of all its files, untracked
 * ones too but not ignored ones, would have, and the same for each checked out
 * submodule. lib/parallel.sh makes the same one for `hydra integrate`. */
#define GATE_DIGEST 72
HYDRA_MUST_USE bool worktree_digest(const char *tree, char digest[GATE_DIGEST]);

int gate_command(int argc, char **argv);
#endif
