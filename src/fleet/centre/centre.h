#ifndef HYDRA_FLEET_CENTRE_CENTRE_H
#define HYDRA_FLEET_CENTRE_CENTRE_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdint.h>

/* What the control centre (hydra-tui) asks hydra for, and how it is started. It
 * reads the heads from the state store by itself (src/tui/store_rows.c); here
 * is what the store does not say. Everything only reads recorded state, unless
 * it says otherwise. Fields never have tabs or line breaks; "-" is a value that
 * is unknown or does not apply. */

/* hydra tui: starts the control centre, or attaches a terminal to one instance
 * for it. Both keep the caller's locale. */
int tui_command(int argc, char **argv);
/* hydra tui --remote-data and the other readings. */
int tui_data_command(int argc, char **argv);
bool tui_wants_data(int argc, char **argv);
/* What of hydra workflow is not a command of its own in main.c: help, the
 * statistics and the readings of the control centre. */
int workflow_command(int argc, char **argv);
/* workflow --workspace-control RUN ACTION REQUEST: an action the user chose in
 * the control centre, with its words in the run's workspace-controls.log. */
int workflow_control_command(int argc, char **argv);
/* workflow plan run: the words are "plan" and those after run. */
int workflow_plan_run_command(int argc, char **argv);
/* Turns the words of hydra workflow and hydra tui into those of the command
 * that does it: "workflow status RUN" into "workflow-status RUN". */
void centre_words(int *argc, char ***argv);

/* --- run.c --- */

/* A hydra-tui of this release, or false. */
HYDRA_MUST_USE bool tui_find(char path[F_PATH]);
int tui_run(int argc, char **argv);
/* Becomes hydra-tui, for what it prints without a terminal. */
int tui_become(int argc, char **argv);
/* tui --attach HEAD INSTANCE [SOCKET] */
int tui_attach(int argc, char **argv);

/* --- runs.c --- */

/* workflow tui-data: at most 32 runs, those that have not ended first.
 *   W run name state kind planning-branch planning-head created completed digest12
 *   N run step kind state attempts needs role head profile started completed
 *   E run step attempt <the agent's receipt, agent_receipt_row>
 *   R run branch spawn-step class retirement detail
 *     (class: run, worker, verifier, or result for the plan's one result head)
 *   X warning */
int runs_print(void);
/* workflow --workspace-links: the branches that the runs name, which does not
 * say that a run owns one. */
int runs_links_print(void);
/* The first line of a run's file, on one line; "-" when it has none. To free,
 * or NULL. */
char *run_line(const char *directory, const char *name);
/* The ID of the hydra exec run that an attempt of a step started, as the start
 * of its output says: that is there before the command ends. */
HYDRA_MUST_USE bool attempt_exec(const char *attempt, char id[64]);

/* --- evidence.c, output.c, diff.c, seen.c, attention.c, statistics.c --- */

/* workflow --workspace-evidence RUN STEP, where STEP can be "-" */
int evidence_print(const char *run, const char *step);
/* tui --head-output BRANCH: the end of what the step that last ran on a head
 * says, instead of a terminal, which a headless head does not have. */
int output_print(const char *branch);
/* tui --diff-data BRANCH: what the head changed since it started, new files too.
 * HYDRA_DIFF 1, then ERROR reason, or BASE commit name, where new files could
 * not be compared LEFT count first, and PATCH whole|cut with the patch. */
int diff_print(const char *branch);
/* workflow attention-seen list | mark IDENTITY REVISION | clear IDENTITY: which
 * items of Inbox the user has seen. It approves, rejects and dismisses nothing;
 * a new revision of an item is unseen again. */
int seen_command(int argc, char **argv);
/* workflow attention --json and attention-data; tui --attention-data adds what
 * other computers report. */
int attention_print(bool json);
int attention_all_print(void);
/* How many other computers are registered. */
size_t remotes_count(void);
/* workflow statistics-data, statistics-json, statistics-compare */
int statistics_print(void);
int statistics_json_print(void);
int statistics_compare(int argc, char **argv);
#endif
