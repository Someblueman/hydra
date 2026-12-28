#ifndef HYDRA_FLEET_EPICS_H
#define HYDRA_FLEET_EPICS_H
#include "fleet/plan/epic.h"
#include "fleet/support/caller.h"

/* hydra epic: a goal and its parts, a graph of plans, and hydra goal: a
 * standing goal. The records of an epic are in the project's state directory,
 * epics/<id>/: draft.json is what was proposed last, approved.json and
 * policy.json what the user approved, head the epic's own head, whose branch
 * collects the results, and parts/<part>/ what was started for a part. The
 * state of a part is worked out from these, never stored
 * (src/fleet/plan/epic_state.c). */

int epic_command(int argc, char **argv);
int goal_command(int argc, char **argv);

/* --- ref.c: an epic by its name --- */

/* by.command is set by whoever makes it. */
struct epic_ref { struct f_caller by; char id[128], directory[F_PATH]; };
/* Another epic of the same project. */
HYDRA_MUST_USE bool epic_ref_to(struct epic_ref *ref, const struct f_caller *by, const char *id);
/* The epic the user means: the one named, or the only one that is open when id
 * is "". Says why there is none. */
HYDRA_MUST_USE bool epic_meant(struct epic_ref *ref, const char *id);
/* Whether its records have the file. */
bool epic_has(const struct epic_ref *ref, const char *name);
void epic_forget(const char *directory, const char *name);
/* The epic it is a part of, "" when it is none, and that part. */
struct epic_outer { char id[128], part[EPIC_TEXT]; };
bool epic_outer(const struct epic_ref *ref, struct epic_outer *outer);
/* The checkout that epics start from and land in. */
HYDRA_MUST_USE bool epic_checkout(const struct f_caller *by, char root[F_PATH]);
/* The worktree of the epic's branch, when it is there. */
HYDRA_MUST_USE bool epic_tree(const struct epic_ref *ref, char tree[F_PATH]);
bool epic_tree_missing(const struct epic_ref *ref);
/* Says that it is not approved yet, unless it is. */
HYDRA_MUST_USE bool epic_approved(const struct epic_ref *ref);
/* The epic as it stands, approved or proposed. Free it when this is true. */
HYDRA_MUST_USE bool epic_open(const struct epic_ref *ref, struct epic *epic);
/* Writes output/policy.json: the project's plan policy, which also authorizes
 * the agent profile of the head that proposed the epic. Says why it cannot. */
HYDRA_MUST_USE bool epic_policy(const struct epic_ref *ref, const char *output);
/* The IDs of the parts for which pick is true, ", " between them; to free. */
char *epic_parts_where(const struct epic *epic, bool (*pick)(const struct epic_part *part));
bool epic_part_unfinished(const struct epic_part *part);
bool epic_part_running(const struct epic_part *part);
/* The lock under which parts start and are merged; says who has it. */
HYDRA_MUST_USE bool epic_lock(const struct epic_ref *ref, const char *what);
void epic_unlock(const struct epic_ref *ref);
/* Tells the conversation that proposed the epic. */
void epic_tell_owner(const struct epic_ref *ref, const char *format, ...) HYDRA_PRINTF(2, 3);

/* Says that the words given make no sense; always false. */
bool epic_misused(const struct f_caller *by, const char *format, ...) HYDRA_PRINTF(2, 3);
/* Words and options in any order: as many as count words that are no option.
 * extra is what to say about one more. */
struct epic_words { const struct f_option *options; const char **words; size_t count; const char *extra; };
HYDRA_MUST_USE bool epic_words(const struct f_caller *by, const struct epic_words *take, int argc, char **argv);

/* --- apart.c: work beside this process --- */

/* What an agent or a step has in its environment must not reach what starts
 * for the user. */
void epic_own_environment(void);
/* Starts hydra with these words in the checkout; nobody waits for it. */
void epic_detached(const struct f_caller *by, const char *const words[]);
/* Does the work in a child with nothing to read, whose output goes to a new
 * file log. Its exit status. */
int epic_apart(const char *log, int (*work)(void *context), void *context);
/* The last error in such a log with what to do about it, on one line, to free. */
char *epic_error_text(const char *log);
/* hydra spawn in a directory; NULL and "" for what is not given. */
struct epic_spawn { const char *directory, *branch, *profile, *prompt_file, *prompt; bool headless; };
/* Becomes it. */
int epic_spawn(void *spawn);
/* The diagnostics of an answer, on one line, to free. */
char *epic_diagnostics(json_object *answer);
/* Records why a part cannot go on. own holds the part's records. */
void epic_problem(const char *own, const char *format, ...) HYDRA_PRINTF(2, 3);

/* --- start.c: what is started for a part --- */

/* An epic that is taken on. stale says that something changed since it was
 * read. */
struct epic_run { const struct epic_ref *ref; char tree[F_PATH]; struct epic epic; bool stale; };
HYDRA_MUST_USE bool epic_run_fresh(struct epic_run *run);
/* The plan a part carries, compiled for the checkout at root into
 * scratch/compiled.json. records, unless NULL, are the epic's: then the agents
 * also hear the goal and what other parts left. */
struct epic_plan { json_object *epic; const char *part, *policy, *root, *records; int64_t attempt; };
/* False and *answer, which says what is wrong with it. */
HYDRA_MUST_USE bool epic_compile(const struct epic_plan *plan, const char *scratch, char digest[65], json_object **answer);
/* The part at that index is ready: starts its plan, the agent that plans it or
 * the one that reviews the epic there. */
void epic_start_ready(struct epic_run *run, size_t at);
/* Starts the plan its agent published, when the user allowed that. */
void epic_start_proposed(struct epic_run *run, size_t at);

/* --- merge.c --- */

/* Merges what a part has done into the epic's branch, and keeps what the part
 * leaves for the others. */
void epic_merge(struct epic_run *run, size_t at);

/* --- advance.c --- */

/* Merges what succeeded, starts what became ready and has the goal measured on
 * what was merged. again: results that could not be merged before are tried
 * once more. Nothing for an epic that is not approved, landed or removed. */
HYDRA_MUST_USE bool epic_advance(const struct epic_ref *ref, bool again);
/* The same in the background, at the end of a run or without one ("-"). */
int epic_advance_after(struct f_caller *by, const char *id, const char *run);

/* --- measure.c: criteria on a commit --- */

/* Measures the criteria of the document on the commit, in a checkout that is
 * kept in directory/goal/tree. The results go to records, which is made anew. */
struct epic_measure { const struct f_caller *by; const char *directory, *records, *commit; json_object *document; };
HYDRA_MUST_USE bool epic_measure_commit(const struct epic_measure *measure);
/* Whether the goal has criteria that were not measured, as they are approved
 * now, on the commit the epic's branch is at. */
bool epic_goal_due(const struct epic_ref *ref);
/* Measures until the branch stays where the latest measurement was. again: a
 * commit that was measured is measured once more. True without doing anything
 * when another process still measures after so many tries. */
HYDRA_MUST_USE bool epic_measure_goal(const struct epic_ref *ref, bool again, long tries);
void epic_measure_detached(const struct epic_ref *ref);
/* How long a user waits for a measurement under way. */
#define EPIC_MEASURE_TRIES 1728000L

/* --- the actions: each takes the words after its name --- */

int epic_new(struct f_caller *by, int argc, char **argv);
int epic_propose(struct f_caller *by, int argc, char **argv);
int epic_review(struct f_caller *by, int argc, char **argv);
int epic_approve(struct f_caller *by, int argc, char **argv);
int epic_retry(struct f_caller *by, int argc, char **argv);
int epic_replan(struct f_caller *by, int argc, char **argv);
int epic_done(struct f_caller *by, int argc, char **argv);
int epic_decision(struct f_caller *by, int argc, char **argv);
int epic_verdict_give(struct f_caller *by, int argc, char **argv);
int epic_land(struct f_caller *by, int argc, char **argv);
int epic_remove(struct f_caller *by, int argc, char **argv);
/* What hydra epic status prints. */
int epic_status_print(const struct epic_ref *ref);
#endif
