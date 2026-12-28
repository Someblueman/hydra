#ifndef HYDRA_FLEET_WORKTREE_LEFTOVER_H
#define HYDRA_FLEET_WORKTREE_LEFTOVER_H
#include "fleet/support/caller.h"
#include "hydra_text.h"

/* Leftover worktrees: the one place that decides what is one, for gc, du,
 * doctor, cleanup and the control centre. Hydra must have made it for sure: a
 * directory called head_<id> directly in the place where this project's
 * worktrees go, whose head has no record and which no other head's record
 * names. Other worktrees there, beside the checkout or called hydra-<branch>
 * are the user's. */
struct leftover {
    char *branch, *path;     /* branch is "-" for a detached HEAD */
    bool dirty;              /* removing it would, or could, lose work */
    bool sized;
    unsigned long long kib;  /* when sized */
};
struct leftovers { struct leftover *rows; size_t count; };
/* Changes nothing and takes no lock. False when git or the records could not
 * be read. Free with leftovers_free either way. */
HYDRA_MUST_USE bool leftovers_load(struct leftovers *left);
void leftovers_free(struct leftovers *left);
/* Measures each, for at most HYDRA_WORKTREE_SIZE_TIMEOUT seconds (5). */
void leftovers_measure(struct leftovers *left);
/* The same for a view that is drawn every few seconds: a size counts for five
 * minutes, and at most three are measured, for a second each. */
void leftovers_measure_cached(struct leftovers *left);
/* "1.5 MiB", or "size unknown". */
void leftover_size(const struct leftover *row, char text[32]);
/* "feature/x (/w/head_ab); 1.5 MiB; no uncommitted changes" */
void leftover_print(const struct leftover *row, const char *before);
/* "2 leftover worktrees from removed tasks, 1.3 GiB; no uncommitted changes in
 * 2"; to free. A size that is not known is said to be, not counted as none. */
char *leftovers_summary(const struct leftovers *left);

/* Whether git status says, or cannot say, that the worktree has changes, or it
 * holds commits that are on no branch. */
bool tree_holds_work(const char *tree);

/* What gc does with worktrees: without apply it only says it, and one with
 * changes is kept unless dirty. only is the one path that is meant, or "". */
struct gc { bool apply, dirty; const char *only, *before; /* each row */ size_t removed; };
/* Removes leftover worktrees and prints a row for each. The branches stay.
 * False when one could not be removed. */
HYDRA_MUST_USE bool gc_leftovers(const struct f_caller *caller, struct gc *gc);
#endif
