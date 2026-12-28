#ifndef HYDRA_FLEET_RUNS_H
#define HYDRA_FLEET_RUNS_H
#include "fleet/definition/definition.h"
#include "fleet/support/caller.h"
#include "fleet/support/json.h"

/* hydra workflow <run|resume|cancel|replay> and hydra workflow plan run: a run
 * is recorded, driven, ended early or taken up again. The process that starts
 * or resumes a run becomes its driver (workflow_drive.h). */

/* What a run of a compiled plan has besides its definition. launch, the record
 * of who asked for it, and round, an expansion round, may be NULL. stage holds
 * the definition and its inputs only until they are recorded. */
struct run_plan { json_object *compiled; const char *accepted, *launch, *round, *stage; };

/* A run that is being recorded: a hidden directory beside the other runs until
 * it is whole. */
struct run_record { const struct f_caller *caller; char id[64], directory[F_PATH], root[F_PATH], commit[80]; };
HYDRA_MUST_USE bool run_put(const struct run_record *record, const char *name, const char *value);
HYDRA_MUST_USE bool run_put_file(const struct run_record *record, const char *name, const char *text);
/* The plan's part of the record. */
HYDRA_MUST_USE bool run_put_plan(const struct run_record *record, const struct run_plan *plan);

/* Records a run of the workflow file, prints its ID and drives it. Answers the
 * exit status, as the next two do. */
int run_start(const struct f_caller *caller, const char *file, const struct run_plan *plan);
/* Drives a run that this process may drive; refuses while another does. */
int run_drive(const struct f_caller *caller, const char *directory);
int run_resume(const struct f_caller *caller, const char *directory);
/* When a run first starts, and how often it was taken up again after its
 * driver was gone. A wait for the user is not a recovery. Statistics only: a
 * value that cannot be saved is left out, never old, and the run goes on. */
void run_count_start(const char *directory);
bool run_event(const char *directory, const char *type, const char *detail);

/* plan run COMPILED --accept DIGEST [--launch DIRECTORY] */
int run_plan_command(int argc, char **argv);
/* workflow-run <run|resume|cancel|replay|plan> ...; for landing also
 * ignored-left <run-dir> <head> <worktree> (step_ignored_left). */
int run_command(int argc, char **argv);
#endif
