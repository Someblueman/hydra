#ifndef HYDRA_TUI_RUN_TEXT_H
#define HYDRA_TUI_RUN_TEXT_H
#include "internal.h"

/* How runs, steps and headless heads are worded (run_text.c, run_graph.c). */

struct step_graph;
/* Run and headless-head presentation (run_text.c). Outputs are caller buffers. */
const char *head_agent_short(const struct app *app, const struct head *head);
const char *run_head_absence(const struct app *app, const struct workflow_head *r);
void format_duration(long long seconds, char *out, size_t size);
void format_tokens(long long value, char *out, size_t size);
const char *run_label_kind(const struct workflow_run *run);
void run_summary_text(const struct app *app, size_t run, char *out, size_t size);
bool run_active(const char *state);
/* A recorded run as a graph (run_graph.c): nodes are its indices from
 * workflow_nodes; and the one branch its result is on, if there is one. */
struct step_graph;
bool step_needed(const struct workflow_model *m, const size_t *nodes, size_t count, const char *id);
bool run_step_graph(const struct workflow_model *m, size_t run, const size_t *nodes, size_t count, struct step_graph *g);
bool run_result_branch(const struct app *app, size_t run, char *out, size_t size);
void run_next_text(const struct app *app, size_t run, char *out, size_t size);
size_t overview_run(struct app *app);
void head_agent_text(const struct app *app, const struct head *h, char *out, size_t size);
const char *head_list_status(const struct app *app, const struct head *h);
const char *head_run_role(const struct app *app, const struct head *h);
void exec_model_text(const struct workflow_exec *e, bool running, char *out, size_t size);
void exec_effort_text(const struct workflow_exec *e, bool running, char *out, size_t size);
void exec_tokens_text(const struct workflow_exec *e, char *out, size_t size);
bool exec_configuration_text(const struct workflow_exec *e, char *out, size_t size);
void step_duration_text(const struct workflow_node *n, char *out, size_t size);
void plan_approval_text(const struct app *app, size_t run, char *out, size_t size);
size_t workflow_nodes(const struct workflow_model *m, size_t run, size_t *indices);
bool workflow_edges(const struct workflow_model *m, const size_t *indices, size_t n,
                            struct kt_edge *edges, size_t *count);
int accept_workflows(struct app *app, FILE *input);
int load_workflow_fixture(struct app *app, const char *fixture);
void workflow_key(struct app *app, enum key_action action);
#endif
