#include "internal.h"
#include "plan_view.h"
#include "run_text.h"
#include "work.h"
#include "plan_draft.h"
#include "plan_summary.h"
#include "step_graph.h"
/* The Plan page: what the plan is for, its whole graph, then each step in
 * words with the agent that runs it, its branch and what it needs. The
 * compiled preview behind it is one key away (i). */

/* The plan as published, joined with the checked graph once Hydra compiled
 * it. When both exist the graph's needs are the ones that will run. */
struct plan_view {
    struct plan_draft draft;
    bool drafted;
    struct step_graph graph;
    struct step_graph_layout layout;
    struct step_graph_look looks[STEP_GRAPH_STEPS];
    const struct plan_draft_step *words[STEP_GRAPH_STEPS];
    const struct workflow_node *checked[STEP_GRAPH_STEPS];
};

static const struct plan_draft_step *draft_step(const struct plan_draft *d, const char *id) {
    size_t i;
    for (i = 0; i < d->step_count; i++) if (!strcmp(d->steps[i].id, id)) return &d->steps[i];
    return NULL;
}

static bool checked_graph(const struct native_plan *p, struct plan_view *v) {
    size_t nodes[KT_GRAPH_MAX_NODES], count, i;
    struct step_graph_item items[STEP_GRAPH_STEPS];
    if (p->state != PLAN_READY || !p->graph.run_count) return false;
    count = workflow_nodes(&p->graph, 0, nodes);
    if (!count || count > STEP_GRAPH_STEPS) return false;
    for (i = 0; i < count; i++) {
        const struct workflow_node *n = &p->graph.nodes[nodes[i]];
        items[i] = (struct step_graph_item){n->id, n->needs, !strcmp(n->kind, "spawn") && step_needed(&p->graph, nodes, count, n->id)};
    }
    if (!step_graph_build(&v->graph, items, count)) return false;
    for (i = 0; i < v->graph.count; i++) {
        v->checked[i] = &p->graph.nodes[nodes[v->graph.item[i]]];
        v->words[i] = v->drafted ? draft_step(&v->draft, v->graph.id[i]) : NULL;
    }
    return true;
}

static bool drafted_needs(const struct plan_draft *d, const char *id) {
    size_t i, length = strlen(id);
    for (i = 0; i < d->step_count; i++) {
        const char *at = d->steps[i].needs;
        for (; at; at = strchr(at, ',') ? strchr(at, ',') + 1 : NULL)
            if (!strncmp(at, id, length) && (!at[length] || at[length] == ',')) return true;
    }
    return false;
}

static bool drafted_graph(struct plan_view *v) {
    struct step_graph_item items[STEP_GRAPH_STEPS];
    const struct plan_draft *d = &v->draft;
    size_t i;
    if (!v->drafted || d->steps_total != d->step_count) return false;
    for (i = 0; i < d->step_count; i++)
        items[i] = (struct step_graph_item){d->steps[i].id, d->steps[i].needs, !strcmp(d->steps[i].kind, "spawn") && drafted_needs(d, d->steps[i].id)};
    if (!step_graph_build(&v->graph, items, d->step_count)) return false;
    for (i = 0; i < v->graph.count; i++) v->words[i] = &d->steps[v->graph.item[i]];
    return true;
}

/* NULL when the plan cannot be read as steps; the page shows its text then. */
static struct plan_view *plan_view_new(const struct native_plan *p) {
    struct plan_view *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->drafted = p->source_bytes && plan_draft_parse(p->source_bytes, p->source_length, &v->draft);
    if (checked_graph(p, v) || drafted_graph(v)) return v;
    free(v);
    return NULL;
}

/* ---- the run of this revision ----------------------------------------------- */

/* The recorded run of the revision on screen, or SIZE_MAX. */
static size_t launched_run(const struct app *app, const struct native_plan *p) {
    return p->state == PLAN_READY && p->launched_run[0] && !strcmp(p->digest, p->launched_digest) ? run_index(app, p->launched_run) : SIZE_MAX;
}

static const char *live_state(const struct app *app, size_t run, const char *id) {
    size_t i;
    for (i = 0; run != SIZE_MAX && i < app->workflows->node_count; i++)
        if (app->workflows->nodes[i].run == run && !strcmp(app->workflows->nodes[i].id, id)) return app->workflows->nodes[i].state;
    return NULL;
}

/* What became of a revision that was approved: its word, and why in out. */
static const char *launch_text(const struct app *app, const struct native_plan *p, char *out, size_t size) {
    size_t run = launched_run(app, p);
    if (p->launched_run[0]) {
        text_set(out, size, "%s%sthe Run page follows it", run == SIZE_MAX ? "" : app->workflows->runs[run].state, run == SIZE_MAX ? "" : dot(app));
        return "RUN RECORDED";
    }
    if (native_plan_launch_failed(p)) { text_set(out, size, "nothing ran; E launches again"); return "LAUNCH FAILED"; }
    text_set(out, size, "awaiting run receipt");
    return "LAUNCH REQUESTED";
}

/* "READY · revision 3 · awaiting you" */
static void plan_state_text(const struct app *app, const struct native_plan *p, char *out, size_t size) {
    static const char *states[][2] = {{"DRAFT", "not validated yet"}, {"VALIDATING", ""}, {"INVALID", "F sends the problems back"},
        {"READY", "awaiting you"}, {"VIEW UNAVAILABLE", ""}, {"RETURNED", "changes requested"}};
    const char *word = states[p->state][0];
    char why[96];
    text_set(why, sizeof(why), "%s", states[p->state][1]);
    if (p->state == PLAN_READY && !strcmp(p->digest, p->launched_digest)) word = launch_text(app, p, why, sizeof(why));
    snprintf(out, size, "%s%srevision %u%s%s", word, dot(app), p->revision, why[0] ? dot(app) : "", why);
}

/* The keys that act on the plan, in words. A revision that already ran is
 * not offered for approval again. */
static void plan_actions(struct app *app, const struct native_plan *p) {
    char text[320] = "", branch[TEXT];
    const char *more = app->ascii ? "..." : "\xe2\x80\xa6";
    bool ready = work_head_plan_ready(app, selected_head(app));
    bool ran = p && p->state == PLAN_READY && p->launched_run[0] && !strcmp(p->digest, p->launched_digest);
    if (ready) text_append(text, sizeof(text), "P read the plan%s  ", more);
    if (ready || (p && !ran && (p->state == PLAN_DRAFT || p->state == PLAN_READY))) text_append(text, sizeof(text), "E approve%s  ", more);
    if (ready || (p && !ran && p->state != PLAN_RETURNED)) text_append(text, sizeof(text), "F request changes%s  ", more);
    if (work_land_worker(app, branch, sizeof(branch))) text_append(text, sizeof(text), "L land %.80s%s  ", branch, more);
    if (work_plan_run(app)) text_append(text, sizeof(text), "r result review  s run status");
    if (!text[0]) return;
    linef(app, "");
    paragraph(app, text, KT_STRONG);
}

/* ---- the graph and the steps --------------------------------------------------- */

/* "5 steps, up to 3 at once" */
static void plan_shape(const struct step_graph *g, unsigned parallelism, char *out, size_t size) {
    size_t most = parallelism && parallelism < g->widest ? parallelism : g->widest;
    text_set(out, size, "%zu step%s", g->count, g->count == 1U ? "" : "s");
    if (g->count == 1U) return;
    if (g->widest == 1U) text_append(out, size, ", one after another");
    else if (most == 1U) text_append(out, size, ", one at a time (the plan's limit is 1)");
    else text_append(out, size, ", up to %zu at once", most);
}

static void plan_graph(struct app *app, const struct native_plan *p, struct plan_view *v, unsigned parallelism) {
    char text[160];
    size_t run = launched_run(app, p), i;
    linef(app, "");
    plan_shape(&v->graph, parallelism, text, sizeof(text));
    paragraph(app, text, KT_STRONG);
    linef(app, "");
    if (!step_graph_place(&v->graph, app->content_width, &v->layout)) {
        paragraph(app, "The graph needs a wider pane (z). Each step below names what it needs.", KT_MUTED);
        linef(app, "");
        return;
    }
    for (i = 0; i < v->graph.count; i++) {
        const char *state = live_state(app, run, v->graph.id[i]);
        v->looks[i].style = KT_BASE;
        v->looks[i].mark = work_state_glyph(app, state ? state : "queued", &v->looks[i].mark_style);
    }
    step_graph_draw(&app->frame, app->content_x, app->line, &v->graph, &v->layout, v->looks, SIZE_MAX);
    app->line += v->layout.height;
    linef(app, "");
}

/* "flag    codex             kill-flag", the branch below when it does not
 * fit beside the rest. */
static void step_heading(struct app *app, const char *id, const char *agent, const char *branch, int name) {
    int width = app->content_width, branch_width = kt_text_width(branch), used = name + 2 + kt_text_width(agent) + 2;
    kt_text_aligned(&app->frame, (struct kt_rect){app->content_x, app->line, name, 1}, id, KT_ALIGN_LEFT, KT_STRONG);
    column(app, name + 2, width - name - 2, KT_BASE, agent);
    if (branch[0] && used + branch_width <= width)
        kt_text_aligned(&app->frame, (struct kt_rect){app->content_x + width - branch_width, app->line, branch_width, 1}, branch, KT_ALIGN_LEFT, KT_MUTED);
    app->line++;
    if (branch[0] && used + branch_width > width) labelled_at(app, 2, "", branch, KT_MUTED);
}

static void plan_step(struct app *app, const struct plan_view *v, size_t at, int name) {
    const struct plan_draft_step *w = v->words[at];
    const struct workflow_node *n = v->checked[at];
    char names[256], text[272];
    const char *agent = w ? (w->agent[0] ? w->agent : w->command ? "command" : w->kind) : n ? n->kind : "";
    step_heading(app, v->graph.id[at], agent, w ? w->head : "", name);
    step_graph_names(&v->graph, at, false, names, sizeof(names));
    if (names[0] && v->graph.widest > 1U) {
        snprintf(text, sizeof(text), "needs %s", names);
        labelled_at(app, 2, "", text, KT_BASE);
    }
    if (w && w->what[0]) labelled_at(app, 2, "", w->what, KT_MUTED);
}

static void plan_steps(struct app *app, const struct plan_view *v) {
    size_t i;
    int name = 0;
    for (i = 0; i < v->graph.count; i++) if (kt_text_width(v->graph.id[i]) > name) name = kt_text_width(v->graph.id[i]);
    if (name > app->content_width / 2) name = app->content_width / 2;
    for (i = 0; i < v->graph.count; i++) plan_step(app, v, i, name);
    linef(app, "");
}

/* ---- the result and the limits --------------------------------------------------- */

/* ", tested by check and lint", or nothing. */
static void result_checks(const struct step_graph *g, const struct step_graph_work *work, size_t at, char *out, size_t size) {
    size_t i, total = 0, index = 0;
    text_set(out, size, "%s", ", tested by ");
    for (i = 0; i < g->count; i++) total += work[i].check && g->needs[i][at];
    for (i = 0; index < total; i++) if (work[i].check && g->needs[i][at]) step_graph_name(out, size, g->id[i], index++, total);
    if (!total) out[0] = '\0';
}

/* "kill-join, tested by check": where the work ends up and what looks at it. */
static bool plan_result(const struct plan_view *v, char *out, size_t size) {
    struct step_graph_work work[STEP_GRAPH_STEPS] = {{NULL, false}};
    char checks[256];
    size_t i, at;
    for (i = 0; i < v->graph.count; i++) {
        const struct plan_draft_step *w = v->words[i];
        if (w) work[i] = (struct step_graph_work){w->agent[0] || w->command ? w->head : NULL, w->check};
    }
    if ((at = step_graph_result(&v->graph, work)) == SIZE_MAX) return false;
    result_checks(&v->graph, work, at, checks, sizeof(checks));
    if (work[at].branch[0]) text_set(out, size, "%s%s", work[at].branch, checks);
    else text_set(out, size, "what step %s leaves%s", v->graph.id[at], checks);
    return true;
}

/* Whether every declared write is inside a branch the plan makes itself. */
static bool writes_own(const struct plan_view *v, const char *writes) {
    const char *at = writes;
    while (*at) {
        size_t length = strcspn(at, ","), i;
        bool own = !strncmp(at, "@spawned:", 9U);
        for (i = 0; !own && v->drafted && i < v->draft.step_count; i++) {
            const struct plan_draft_step *s = &v->draft.steps[i];
            size_t head = strlen(s->head);
            own = !strcmp(s->kind, "spawn") && head && head < length && !strncmp(at, s->head, head) && at[head] == ':';
        }
        if (!own) return false;
        at += length;
        at += strspn(at, ", ");
    }
    return true;
}

/* What the plan may use: the compiled budgets once Hydra checked it, else
 * what the draft declares. */
static void plan_bounds(struct app *app, unsigned heads, unsigned minutes) {
    char text[80] = "";
    if (heads) text_append(text, sizeof(text), "%u branch%s", heads, heads == 1U ? "" : "es");
    if (minutes) text_append(text, sizeof(text), "%sat most %u min", text[0] ? ", " : "", minutes);
    if (text[0]) labelled_at(app, 8, "Limits", text, KT_BASE);
}
static void plan_limits(struct app *app, const struct native_plan *p, const struct plan_view *v, const struct plan_summary *s) {
    char text[1100];
    unsigned heads = s ? s->heads : v->draft.heads, minutes = s ? s->minutes : v->draft.minutes;
    const char *writes = s ? s->writes : v->draft.writes, *tools = s ? s->tools : v->draft.tools, *host = s ? s->host : v->draft.host;
    if (plan_result(v, text, sizeof(text))) labelled_at(app, 8, "Result", text, KT_BASE);
    plan_bounds(app, heads, minutes);
    labelled_at(app, 8, "Writes", writes_own(v, writes) ? "only its own branches" : writes, KT_BASE);
    if (tools[0]) labelled_at(app, 8, "Tools", tools, KT_BASE);
    if (host[0]) labelled_at(app, 8, "Runs on", host, KT_BASE);
    if (p->state != PLAN_DRAFT) return;
    linef(app, "");
    paragraph(app, "Hydra has not checked this draft yet. Approving it (E) validates exactly this revision first; "
              "nothing runs if validation finds a problem, and the problems show here.", KT_MUTED);
}

/* ---- the document ------------------------------------------------------------------ */

/* The plan's text itself: the compiled preview, the problems validation
 * found, or a draft as published when it cannot be read as a plan. */
static void plan_document(struct app *app, const struct native_plan *p, const char *title) {
    const char *text = p->state == PLAN_DRAFT && p->source_bytes ? p->source_bytes : p->text;
    size_t length = p->state == PLAN_DRAFT && p->source_bytes ? p->source_length : p->text_length;
    size_t offset = 0;
    if (!text || !length) return;
    section(app, title);
    while (offset < length) {
        const char *end = memchr(text + offset, '\n', length - offset);
        size_t line = end ? (size_t)(end - text - offset) : length - offset;
        size_t skip = 0;
        char buffer[1024];
        text_set(buffer, sizeof(buffer), "%.*s", (int)(line < sizeof(buffer) ? line : sizeof(buffer) - 1U), text + offset);
        paragraph_skip(app, buffer[0] ? buffer : " ", KT_BASE, &skip);
        offset += line + 1;
    }
}

/* The compiled preview, exactly as the approval binds it. */
static void plan_technical(struct app *app, const struct native_plan *p) {
    if (app->diagnostics) { plan_document(app, p, "Technical (compiled preview)"); return; }
    linef(app, "");
    paragraph(app, "i shows the compiled preview", KT_MUTED);
}

/* The plan itself, under the budgets Hydra compiled when it has. */
static void plan_account(struct app *app, const struct native_plan *p, struct plan_view *v) {
    struct plan_summary summary;
    bool checked = p->state == PLAN_READY && p->text && plan_summary_parse(p->text, p->text_length, &summary);
    plan_graph(app, p, v, checked ? summary.parallelism : v->draft.parallelism);
    plan_steps(app, v);
    plan_limits(app, p, v, checked ? &summary : NULL);
}

static void plan_heading(struct app *app, const struct native_plan *p) {
    char text[TEXT + 160];
    plan_state_text(app, p, text, sizeof(text));
    paragraph(app, text, p->state == PLAN_INVALID ? KT_WARNING : KT_STRONG);
    if (p->state == PLAN_READY && p->launch_failure[0] && native_plan_launch_failed(p)) paragraph(app, p->launch_failure, KT_WARNING);
    if (p->objective[0]) { linef(app, ""); paragraph(app, p->objective, KT_BASE); }
    /* Anything Hydra says about a plan it did not accept comes before the plan. */
    if (p->state != PLAN_READY && p->state != PLAN_DRAFT) plan_document(app, p, p->state == PLAN_INVALID ? "Problems" : "Hydra says");
}

static void plan_loaded(struct app *app, const struct native_plan *p) {
    struct plan_view *v = plan_view_new(p);
    plan_heading(app, p);
    if (v) plan_account(app, p, v);
    plan_actions(app, p);
    if (!v && p->state == PLAN_DRAFT) plan_document(app, p, "Draft as published");
    if (p->state == PLAN_READY) plan_technical(app, p);
    free(v);
}

static void plan_published(struct app *app, const struct head *h) {
    char text[TEXT + 160];
    snprintf(text, sizeof(text), "Plan ready%spublished by %s's agent", dot(app), h->branch);
    paragraph(app, text, KT_WARNING);
    linef(app, "");
    paragraph(app, "Nothing runs until you approve it. P shows the plan and its graph here. E reads this revision under the guided policy "
              "and approves exactly it (one confirmation); F sends it back to the agent with your feedback.", KT_BASE);
    plan_actions(app, NULL);
}

void work_plan_draw(struct app *app) {
    const struct head *h = selected_head(app);
    const struct native_plan *p = app->plan;
    bool mine = plan_mine(app, h);
    /* A plan imported from files, with no head selected. */
    if (!h && p && !p->proposal_head[0]) { plan_loaded(app, p); return; }
    if (!h) return;
    if (mine) plan_loaded(app, p);
    else if (work_head_plan_ready(app, h)) plan_published(app, h);
    else { paragraph(app, "No plan on screen for this head.", KT_MUTED); plan_actions(app, NULL); }
    launched_runs(app, h, 3, "Runs it launched", 8);
}
