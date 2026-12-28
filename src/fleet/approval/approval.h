#ifndef HYDRA_FLEET_APPROVAL_H
#define HYDRA_FLEET_APPROVAL_H
#include "fleet/fleet.h"
#include "fleet/workflow/workflow_bindings.h"
#include "fleet/workflow/workflow_drive.h"
#include "hydra_text.h"
#include <stdint.h>

/* The questions of a run to its user. A step of the kind approval-wait makes a
 * request, a directory in <run>/approvals: what is asked, about which commit,
 * and binding.tsv, all evidence the answer is about. An answer counts only
 * while the evidence is the same; when it changed or the time is over, the step
 * asks again. This is apart from `hydra gate approve`, which a workflow gives
 * by itself. */
struct approval_run { const char *directory; struct wdr_run events; };
void approval_open(struct approval_run *run, const char *directory);
/* The name of the lock on the step's question, for f_lock. */
HYDRA_MUST_USE bool approval_lock_name(const struct approval_run *run, const char *step, char name[256]);

HYDRA_MUST_USE bool approval_step(const struct approval_run *run, const char *step, char directory[F_PATH]);

struct approval_request { char id[64], directory[F_PATH], step[256], head[512], gate[256], digest[WB_DIGEST], answer[16]; int64_t expires; };
HYDRA_MUST_USE bool approval_load(const struct approval_run *run, const char *id, struct approval_request *request);
/* Whether its time is over, and whether its evidence is still *same; false when
 * the evidence cannot be read. */
bool approval_over(const struct approval_request *request);
HYDRA_MUST_USE bool approval_same(const struct approval_run *run, const struct approval_request *request, bool *same);
HYDRA_MUST_USE bool approval_event(struct approval_run *run, const struct approval_request *request, const char *type, const char *more);

/* The evidence for a request of step about a head: the text of binding.tsv
 * and its digest. Free text. */
struct approval_binding { char *text, digest[WB_DIGEST]; };
HYDRA_MUST_USE bool approval_bind(const struct approval_run *run, const char *step, const char *head, const char *gate, struct approval_binding *binding);

/* What the graph says of a step: its fields by number, "" for none. */
enum { GRAPH_ID = 1, GRAPH_KIND = 2, GRAPH_NEEDS = 3, GRAPH_HEAD = 6, GRAPH_BRANCH = 7, GRAPH_PROFILE = 9, GRAPH_MESSAGE = 11, GRAPH_NAME = 12, GRAPH_TIMEOUT = 16, GRAPH_FIELDS = 17 };
struct graph_step { char *field[GRAPH_FIELDS]; };
struct graph { char *text; struct graph_step *steps; size_t count; };
HYDRA_MUST_USE bool graph_load(struct graph *graph, const char *run);
void graph_free(struct graph *graph);
const struct graph_step *graph_find(const struct graph *graph, const char *id);

/* The step asks, or passes when its plan needs no answer about this commit. */
HYDRA_MUST_USE bool approval_ask(struct approval_run *run, const char *step);
/* Takes up the answers of all steps that wait; asks again where one is stale.
 * False when the run has to be recovered. */
HYDRA_MUST_USE bool approval_take_up(struct approval_run *run);
/* Whether the answers that a step depends on still hold. In a plan the first
 * dependent to start releases the question: what the others find changed after
 * that is the work of the plan's own steps. */
HYDRA_MUST_USE bool approval_guard(struct approval_run *run, const char *step);
/* Records the answer "approve" or "reject". False when the request is
 * unknown, over, changed, or answered otherwise. */
HYDRA_MUST_USE bool approval_answer(struct approval_run *run, const char *request, const char *answer, const char *by);
/* Makes a plan take up an answer, or ask again, without a resume by the user;
 * other workflows wait for one. */
bool approval_wake(struct approval_run *run);

/* What the commands that are still shell ask for:
 * workflow-approval answer|take-up|wake <run-dir> ... */
int approval_command(int argc, char **argv);
/* hydra workflow <requests|decide> */
int workflow_answers_command(int argc, char **argv);
#endif
