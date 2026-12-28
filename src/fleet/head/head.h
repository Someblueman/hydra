#ifndef HYDRA_FLEET_HEAD_HEAD_H
#define HYDRA_FLEET_HEAD_HEAD_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "hydra_text.h"

/* A head is a worktree, a terminal and a record of both. Here they are looked
 * after together. What these functions say to the user goes to standard
 * output, and why something was not done to standard error. */

/* --- tree.c: the worktree --- */

/* Committed or half-done work that would be lost with the worktree although
 * git status shows it clean, a line for each: a rebase or merge in progress,
 * commits of a detached HEAD that no ref reaches, and commits or changes in a
 * submodule, whose repository goes with the worktree. False when it could not
 * be told. */
HYDRA_MUST_USE bool tree_unkept(const char *tree, struct hydra_text *lines);
/* Whether the worktree can be removed without losing work, or why not. ASK
 * lets the user, or a caller without a terminal, give up untracked files;
 * PROTECT refuses them; ANSWERED means the question was answered before. */
enum tree_untracked { TREE_ASK, TREE_PROTECT, TREE_ANSWERED };
HYDRA_MUST_USE bool tree_removable(const char *tree, enum tree_untracked untracked);
/* Why Hydra puts and removes no worktree at a path, or NULL. */
const char *tree_path_wrong(const char *path);
/* Removes it with all that is in it. The branch stays. */
HYDRA_MUST_USE bool tree_remove(const char *tree);
/* Whether git and Hydra take the name; says why not. */
HYDRA_MUST_USE bool branch_valid(const char *name);
/* Whether there is such a branch here or, unless local, at origin. */
bool branch_there(const char *name, bool local);
/* Checks out the branch in a new worktree; a branch that is new starts at the
 * commit base. */
HYDRA_MUST_USE bool tree_make(const char *branch, const char *path, const char *base);
/* Whether nobody is there to answer, as HYDRA_NONINTERACTIVE or CI say. */
bool unattended(void);
/* Asks; only y and yes are a yes. */
bool confirmed(const char *format, ...) HYDRA_PRINTF(1, 2);

/* --- hook.c --- */

/* What a hook is told; NULL is nothing. */
struct hook_about { const char *tree, *repository, *session, *branch, *project, *head, *instance; };
/* Runs hooks/<name> of the worktree's .hydra, else the repository's, else
 * HYDRA_HOME, when it is there. One of a repository runs only while the user
 * trusts its .hydra. True when it ran; how it ended changes nothing. */
bool hook_run(const char *name, const struct hook_about *about);

/* --- transcript.c --- */

/* Keeps what the head's terminal shows, up to 2000 lines and 1 MiB, with the
 * record: policy "redacted" takes out what looks like a secret, "full" does
 * not, and "none" keeps nothing. */
HYDRA_MUST_USE bool transcript_keep(const struct f_head *head, const char *instance, const char *session, const char *policy);
/* Takes out the values of names that end in TOKEN, SECRET, PASSWORD or KEY and
 * words that start with sk-; to free, or NULL. */
char *transcript_redact(const char *text);

/* --- remove.c --- */

struct removal { enum tree_untracked untracked; const char *transcript; };
/* Closes the head's terminal, removes its worktree and marks its record as
 * stopped, unless work would be lost. Can be repeated after a failure. */
HYDRA_MUST_USE bool head_remove(const char *branch, const struct removal *how);

/* Whether the head should run in a terminal that is gone. */
bool head_lost(const char *branch);
/* Marks such a head as stopped, unless another command brings it back. */
HYDRA_MUST_USE bool head_end_lost(const char *branch);

/* hydra kill; head-remove for what is still shell. */
int kill_command(int argc, char **argv);
int head_remove_command(int argc, char **argv);
/* kill --dry-run: what would be removed, for each head. */
void removal_preview(const struct f_heads *heads, const bool *chosen);
#endif
