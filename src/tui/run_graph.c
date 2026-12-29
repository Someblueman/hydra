#include "internal.h"
#include "run_text.h"
#include "step_graph.h"
/* A recorded run as a step graph, and the branch its result is on. */

bool step_needed(const struct workflow_model *m, const size_t *nodes, size_t count, const char *id) {
    size_t i, length = strlen(id);
    for (i = 0; i < count; i++) {
        const char *at = m->nodes[nodes[i]].needs;
        while (at) {
            if (!strncmp(at, id, length) && (!at[length] || at[length] == ',')) return true;
            at = strchr(at, ',');
            if (at) at++;
        }
    }
    return false;
}

/* A plan's spawn step only makes the branch another step works on, so it
 * folds into that step; one that went wrong stands on its own. */
static bool folds(const struct workflow_model *m, size_t run, const size_t *nodes, size_t count, const struct workflow_node *n) {
    return !strcmp(m->runs[run].kind, "plan") && !strcmp(n->kind, "spawn") && strcmp(n->state, "failed") &&
        strcmp(n->state, "recovery-required") && strcmp(n->state, "waiting-approval") && step_needed(m, nodes, count, n->id);
}

bool run_step_graph(const struct workflow_model *m, size_t run, const size_t *nodes, size_t count, struct step_graph *g) {
    struct step_graph_item items[STEP_GRAPH_STEPS];
    size_t i;
    if (count > STEP_GRAPH_STEPS) return false;
    for (i = 0; i < count; i++) {
        const struct workflow_node *n = &m->nodes[nodes[i]];
        items[i] = (struct step_graph_item){n->id, n->needs, folds(m, run, nodes, count, n)};
    }
    return step_graph_build(g, items, count);
}

/* The only head of a role the run created, or NULL. */
static const char *sole_head(const struct workflow_model *m, size_t run, const char *role) {
    const char *branch = NULL;
    size_t i;
    for (i = 0; i < m->head_count; i++) {
        if (m->heads[i].run != run || strcmp(m->heads[i].role, role)) continue;
        if (branch) return NULL;
        branch = m->heads[i].branch;
    }
    return branch;
}

/* The one head that can only be the result: the recorded one, a single worker
 * or the run's own head. */
static const char *result_head(const struct workflow_model *m, size_t run) {
    static const char *const roles[] = {"result", "worker", "run"};
    const char *branch = NULL;
    size_t i;
    for (i = 0; !branch && i < sizeof(roles) / sizeof(roles[0]); i++) branch = sole_head(m, run, roles[i]);
    return branch;
}

/* The branch that holds a run's result: the head the run recorded for it, else
 * the branch the checks looked at. Several workers can feed one step that
 * joins their work: the result is on that step's branch, not on the first
 * worker's. False when no single branch holds it. */
bool run_result_branch(const struct app *app, size_t run, char *out, size_t size) {
    const struct workflow_model *m = app->workflows;
    size_t nodes[KT_GRAPH_MAX_NODES], count, i, at = SIZE_MAX;
    struct step_graph_work work[STEP_GRAPH_STEPS];
    struct step_graph *g;
    const char *branch = result_head(m, run);
    count = branch ? 0 : workflow_nodes(m, run, nodes);
    g = count && count <= STEP_GRAPH_STEPS ? malloc(sizeof(*g)) : NULL;
    if (g && run_step_graph(m, run, nodes, count, g)) {
        for (i = 0; i < g->count; i++) {
            const struct workflow_node *n = &m->nodes[nodes[g->item[i]]];
            work[i] = (struct step_graph_work){strcmp(n->kind, "exec") || !n->head[0] ? NULL : n->head, !strcmp(n->role, "verify")};
        }
        if ((at = step_graph_result(g, work)) != SIZE_MAX) branch = work[at].branch;
    }
    free(g);
    if (!branch) return false;
    copy_text(out, size, branch);
    return true;
}
