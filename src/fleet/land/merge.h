#ifndef HYDRA_FLEET_LAND_MERGE_H
#define HYDRA_FLEET_LAND_MERGE_H
#include "fleet/claims/claims.h"
#include "fleet/state/records.h"

/* Merges that Hydra makes in a checkout: the commit that was there is kept
 * first, and a merge that does not work out leaves the checkout as it was. */

/* --- predict.c --- */

/* The files that a merge of the two commits would leave in conflict. False when
 * git could not say. */
HYDRA_MUST_USE bool merge_conflicts(const char *tree, const char *left, const char *right, struct f_names *found);
/* The same as a yes or no; yes when git could not say. */
bool merge_would_conflict(const char *tree, const char *left, const char *right);

/* --- archive.c --- */

/* What is kept of a merge, in heads/<head>/archives/<land or sync>/<run>. */
struct archive { char run[64], directory[F_PATH]; };
HYDRA_MUST_USE bool archive_make(struct archive *archive, const struct subject *subject, const char *kind, const char *commit, const char *tree);
/* Keeps the commit that is checked out, before a merge with other: in a file
 * from which this repository can fetch it back, and a ref for what the file
 * builds on. */
HYDRA_MUST_USE bool archive_bundle(const char *tree, const char *commit, const char *other, const char *file, const char *ref);

/* --- merge.c --- */

/* Whether the worktree has nothing that a commit lacks, untracked files too;
 * says why not, naming it label. */
HYDRA_MUST_USE bool tree_clean(const struct f_caller *by, const char *tree, const char *label);
/* Whether git status names anything, or cannot be read. */
bool tree_dirty(const char *tree);
/* Whether its tracked files are as committed. */
bool tracked_clean(const char *tree);
/* Whether a merge there is neither committed nor given up. */
bool merge_unfinished(const char *tree);
/* Whether its branch has the commit already. */
bool has_commit(const char *tree, const char *commit);
/* The branch that is checked out; "" when there is none. */
void branch_of(const char *tree, char *branch, size_t size);
/* The commit that a name stands for. */
#define COMMIT 72
HYDRA_MUST_USE bool commit_of(const char *tree, const char *name, char commit[COMMIT]);

/* message NULL takes git's own, and ahead lets a branch that has nothing of its
 * own just move forward. */
struct merge { const char *tree, *commit, *message; bool ahead; };
enum merge_end { MERGE_DONE, MERGE_CONFLICT, MERGE_REFUSED, MERGE_STUCK };
/* Merges, with what git said in the archive. CONFLICT and REFUSED: the
 * checkout is as it was; STUCK: it is not. */
enum merge_end merge_make(const struct merge *merge, const struct archive *archive);
/* Says whether a merge into what is checked out would work. */
int merge_simulate(const char *tree, const char *commit);
#endif
