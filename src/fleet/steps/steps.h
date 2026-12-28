#ifndef HYDRA_FLEET_STEPS_H
#define HYDRA_FLEET_STEPS_H
#include "fleet/plan/plan_rounds.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/workflow_drive.h"
#include "hydra_text.h"
#include <stdio.h>

/* The worker of one attempt of one step: a process of its own, which the run
 * driver forks (start_worker). It gets the inputs ready, runs the step's
 * command as a child with its output in the attempt's stdout and stderr, and
 * records what came of it: a commit, a review, a report, the sealed outputs,
 * and last the state, which the driver reads. */

/* A line of the run's graph.tsv: its fields by number, "" for none ("-"). */
enum { ROW_KIND = 2, ROW_RETRY = 4, ROW_IDEMPOTENT = 5, ROW_HEAD = 6, ROW_BRANCH, ROW_GROUP, ROW_PROFILE, ROW_COMMAND, ROW_MESSAGE, ROW_NAME, ROW_BY,
    ROW_REASON, ROW_POLICY, ROW_TIMEOUT, ROW_FORCE, ROW_ALLOW, ROW_ARGV, ROW_FIELDS };
struct step_row { char *text, *field[ROW_FIELDS]; };
/* The line of a file of the run that starts with the tag and the ID, one of
 * which may be NULL: with no tag the ID comes first. False when there is none; free
 * with step_row_free either way. */
HYDRA_MUST_USE bool step_row(struct step_row *row, const char *run, const char *file, const char *tag, const char *id);
void step_row_free(struct step_row *row);

struct step {
    struct wdr_run run;
    size_t index;
    const char *id;
    char record[F_PATH], attempt[F_PATH];    /* steps/<id> and its attempt-<n> */
    char inputs[F_PATH], outputs[F_PATH];    /* of the attempt; "" without data */
    struct step_row row;
    /* What Hydra does itself for a step on one of a plan's own heads
     * (plan_hooks): its kind, "" for none, the head and the rest. */
    struct step_row hook;
    const char *does, *head, *rest;
    char tree[F_PATH];                       /* the head's worktree */
    char prompt[F_PATH];                     /* in place of the step's own prompt */
    struct plan_round round;
    bool plan, data;
    char *locale;                            /* the caller's LC_ALL, for the commands of the step */
};
/* Does the attempt; the exit status of the process. The signal dispositions
 * are those the driver was started with. */
int step_work(const char *run, const char *id, const char *number);
/* The same for a step that is a task on another computer. */
int step_task(struct step *step);
bool step_does(const struct step *step, const char *what);
/* A file of the attempt. */
HYDRA_MUST_USE bool step_file(const struct step *step, const char *name, char path[F_PATH]);
/* Saves an answer, which it frees, in a file of the attempt; whether it says ok. */
HYDRA_MUST_USE bool step_answer(const struct step *step, const char *name, json_object *answer);
/* "prepare", "seal" or "verify-output" of the step's data, with the answer in
 * a file of the attempt. */
HYDRA_MUST_USE bool step_data(struct step *step, const char *what, const char *answer);
void step_event(struct step *step, const char *type, const char *detail);

/* --- command.c: the child that does the work --- */

/* Does the work of the step in this process, whose output is the attempt's. */
typedef int (*step_job)(struct step *step);
/* Runs job in a child, whose PID the step records meanwhile, and answers its
 * status: 143 when the step was cancelled. */
int step_run(struct step *step, step_job job, const char *out, const char *errors);
/* From here until step_run has ended, a cancellation is noted and stops the
 * child. */
void step_trap(void);
/* Whether the step was cancelled before its command ended. */
bool step_cancelled(void);
/* The step's own command, through hydra. Replaces this process. */
int step_command(struct step *step);
/* Runs a hydra command with the caller's locale and answers its status. */
int step_hydra(const struct step *step, char *const argv[]);

/* --- git.c --- */

/* Git in a worktree, whatever repository the environment names. */
struct git { pid_t pid; FILE *out; };
/* Its output is read from out; what it complains about goes to errors, a
 * descriptor, or nowhere (-1). */
HYDRA_MUST_USE bool git_open(struct git *git, const char *tree, int errors, const char *const args[]);
/* Its exit status. */
int git_close(struct git *git);
int git_run(const char *tree, int errors, const char *const args[]);
/* The first line of its output, to free, or NULL when it failed. */
char *git_answer(const char *tree, const char *const args[]);
/* The commit the worktree is on, saved in directory/name. */
HYDRA_MUST_USE bool git_record_head(const char *tree, const char *directory, const char *name);
/* The options of a command that commits: Hydra's name where git knows none for
 * the user. */
#define GIT_IDENTITY 4
void git_identity(const char *tree, const char *options[GIT_IDENTITY]);

/* --- commit.c: what an agent left becomes a commit --- */

/* Lists the files that git ignores in the worktree, without the caches that
 * tools make again, in record/ignored-before. */
HYDRA_MUST_USE bool step_note_ignored(const struct step *step);
/* Commits it; says to say why it cannot. */
HYDRA_MUST_USE bool step_commit(struct step *step, FILE *say);
/* Records the commit the worktree is on, and offers it as the output "commit"
 * unless the step wrote that itself. */
HYDRA_MUST_USE bool step_offer_commit(const struct step *step);
/* Whether the files are as they were before the step first started, and why
 * that is a failure. */
bool step_unchanged(const struct step *step);
void step_explain_unchanged(const struct step *step, FILE *say);
/* Before a command: how the worktree differs from its commit. */
HYDRA_MUST_USE bool step_note_tree(const struct step *step);
/* Prints the ignored files that the run's agents made on a head and that are
 * still in its worktree; at most limit of them, joined, when text is given. */
size_t step_ignored_left(const char *run, const char *head, const char *tree, struct hydra_text *text, size_t limit);

/* --- review.c, merge.c, push.c: the steps that Hydra does --- */

/* Gets the step's head ready and looks whether there is anything to do. */
HYDRA_MUST_USE bool step_prepare(struct step *step);
/* The prompt of a fix: the plan's own with what the reviewer found. */
HYDRA_MUST_USE bool step_fix_start(struct step *step);
int step_skip(struct step *step);
HYDRA_MUST_USE bool step_review_finish(struct step *step, int status);
int step_merge(struct step *step);
int step_away(struct step *step);
int step_push(struct step *step);
int step_checks(struct step *step);

/* --- accept.c, retire.c, notices.c: what the driver does besides the steps.
 * Each answers an exit status. --- */

/* Verifies the result of a plan's run and records it for landing. */
int run_accept(const char *run);
/* Removes the heads on which a finished plan run only checked. */
int run_retire(const char *run);
/* Tells the conversation the plan came from, and the plan's epic, of an event. */
int run_notify(const char *run, const char *step, const char *type);
#endif
