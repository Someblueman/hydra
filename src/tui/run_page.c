#include "internal.h"
#include "observations.h"
#include "outline.h"
#include "run_text.h"
#include "statistics_view.h"
#include "work.h"
#include "step_graph.h"
/* The Run page: the run in one line, its whole graph, when each step ran,
 * then the selected step with its recorded evidence. */

/* What the page draws from: the run's steps and their graph. */
struct run_view {
    size_t run, count, nodes[KT_GRAPH_MAX_NODES];
    struct step_graph graph;
    struct step_graph_layout layout;
    struct step_graph_look looks[STEP_GRAPH_STEPS];
    bool placed;
};

/* The step at a position of the reading order. */
static const struct workflow_node *view_node(const struct app *app, const struct run_view *v, size_t at) {
    return &app->workflows->nodes[v->nodes[v->graph.item[at]]];
}

/* ---- which step ------------------------------------------------------------- */

static bool state_is(const struct workflow_node *n, const char *state) { return !strcmp(n->state, state); }

static size_t step_in_state(const struct app *app, const struct run_view *v, const char *state) {
    size_t i;
    for (i = 0; i < v->graph.count; i++) if (state_is(view_node(app, v, i), state)) return i;
    return SIZE_MAX;
}

/* The step worth looking at first: the last one on the selected head, else
 * one that failed, waits for the user or runs, else the last one. */
static size_t step_of_interest(const struct app *app, const struct run_view *v) {
    static const char *const states[] = {"failed", "recovery-required", "interrupted", "waiting-approval", "running"};
    const struct head *h = app->run_row ? NULL : selected_head((struct app *)app);
    size_t i, at;
    for (i = v->graph.count; h && i-- > 0;) if (!strcmp(view_node(app, v, i)->head, h->branch)) return i;
    for (i = 0; i < sizeof(states) / sizeof(states[0]); i++) if ((at = step_in_state(app, v, states[i])) != SIZE_MAX) return at;
    return v->graph.count - 1U;
}

/* The selected step's position. Until the user picks a step the page follows
 * the run; a step that is folded away gives way to the one worth a look. */
static size_t view_selected(struct app *app, const struct run_view *v) {
    size_t at = app->step_picked ? step_graph_position(&v->graph, app->workflow_node) : SIZE_MAX;
    if (at == SIZE_MAX) at = step_of_interest(app, v);
    app->workflow_node = v->graph.item[at];
    return at;
}

/* Turns to a run. Another run than before is followed until a step is picked. */
void run_show(struct app *app, size_t run) {
    if (app->workflow_run == run) return;
    app->workflow_run = run; app->workflow_node = 0; app->step_picked = false;
}

static bool view_graph(const struct app *app, size_t run, struct run_view *v) {
    v->run = run;
    v->count = workflow_nodes(app->workflows, run, v->nodes);
    return v->count <= KT_GRAPH_MAX_NODES && run_step_graph(app->workflows, run, v->nodes, v->count, &v->graph);
}

/* j and k go through the steps in the order they are listed. */
void run_step_move(struct app *app, int direction) {
    size_t run = work_run(app), at;
    struct run_view *v = run == SIZE_MAX ? NULL : calloc(1, sizeof(*v));
    if (v && view_graph(app, run, v)) {
        at = view_selected(app, v);
        if (direction > 0 && at + 1U < v->graph.count) at++;
        if (direction < 0 && at) at--;
        app->workflow_node = v->graph.item[at];
        app->step_picked = true;
        if (app->workspace) app->workspace->scroll[WORK_RUN] = 0;
    }
    free(v);
}

/* Enter: the conversation of the head the selected step runs on. */
void run_step_open(struct app *app) {
    size_t run = work_run(app);
    struct run_view *v = run == SIZE_MAX ? NULL : calloc(1, sizeof(*v));
    if (v && view_graph(app, run, v)) {
        const struct workflow_node *n = view_node(app, v, view_selected(app, v));
        const struct head *h = n->head[0] ? head_for_branch(app, n->head) : NULL;
        if (h) {
            run_set_expanded(app, run, true);
            app->run_row = app->task_row = false; app->selected = (size_t)(h - app->model.heads);
            work_focus_conversation(app);
        } else notice_set(app, n->head[0] ? "Step %s ran on %s, which is no longer active" : "Step %s runs on no head of its own", n->id, n->head);
    }
    free(v);
}

/* ---- the lead and the graph -------------------------------------------------- */

struct run_times { long long start, end; };

/* From the first step's start to the last one's end, or to now. */
static struct run_times view_times(const struct app *app, const struct run_view *v) {
    struct run_times t = {-1, -1};
    size_t i;
    for (i = 0; i < v->graph.count; i++) {
        const struct workflow_node *n = view_node(app, v, i);
        long long end = n->completed >= n->started ? n->completed : state_is(n, "running") ? (long long)time(NULL) : n->started;
        if (n->started < 0) continue;
        if (t.start < 0 || n->started < t.start) t.start = n->started;
        if (end > t.end) t.end = end;
    }
    return t;
}

/* "running · 1 of 5 done · 2 working · plan run kill-dry-run", the run's
 * name on a row of its own where the pane is narrow. Returns the rows. */
static int run_lead(struct app *app, struct kt_rect r, const struct run_view *v, struct run_times times) {
    const struct workflow_run *wr = &app->workflows->runs[v->run];
    struct kt_style tone;
    const char *mark = work_state_glyph(app, wr->state, &tone);
    char text[TEXT + 160], name[TEXT + 32], took[32];
    size_t i, done = 0, working = 0;
    bool fits;
    for (i = 0; i < v->graph.count; i++) {
        done += state_is(view_node(app, v, i), "succeeded");
        working += state_is(view_node(app, v, i), "running");
    }
    text_set(text, sizeof(text), "%s%s%zu of %zu done", wr->state, dot(app), done, v->graph.count);
    if (working) text_append(text, sizeof(text), "%s%zu working", dot(app), working);
    else if (times.start >= 0 && !run_active(wr->state)) {
        format_duration(times.end - times.start, took, sizeof(took));
        text_append(text, sizeof(text), "%s%s", dot(app), took);
    }
    text_set(name, sizeof(name), "%s %s", run_label_kind(wr), wr->name);
    fits = 2 + kt_text_width(text) + kt_text_width(dot(app)) + kt_text_width(name) < r.width;
    if (fits) text_append(text, sizeof(text), "%s%s", dot(app), name);
    kt_text(&app->frame, (struct kt_rect){r.x, r.y, 1, 1}, mark, tone);
    kt_text_aligned(&app->frame, (struct kt_rect){r.x + 2, r.y, r.width - 3, 1}, text, KT_ALIGN_LEFT, KT_STRONG);
    if (fits) return 1;
    kt_text_aligned(&app->frame, (struct kt_rect){r.x + 2, r.y + 1, r.width - 3, 1}, name, KT_ALIGN_LEFT, KT_MUTED);
    return 2;
}

static int step_row(const struct step_graph_layout *l, size_t at) {
    size_t i;
    for (i = 0; i < l->slot_count; i++) if (!l->slots[i].via && l->slots[i].step == at) return l->slots[i].y;
    return 0;
}

/* Cards stand in the middle of the pane, lines of text at its left edge. */
static int graph_left(const struct step_graph_layout *l, int width) {
    size_t i;
    int right = 0;
    for (i = 0; l->cards && i < l->slot_count; i++) if (l->slots[i].x + l->slots[i].width > right) right = l->slots[i].x + l->slots[i].width;
    return right ? (width - right) / 2 : 0;
}

/* The whole graph; one that is taller than r keeps the selected step in it. */
static void run_graph(struct app *app, struct kt_rect r, const struct run_view *v, size_t selected) {
    struct kt_canvas c;
    int top = 0;
    if (r.height < 1 || !kt_canvas_view(&c, &app->frame, r)) return;
    if (!v->placed) {
        kt_text_aligned(&c, (struct kt_rect){0, 0, r.width, 1}, "The graph needs a wider pane (z)", KT_ALIGN_LEFT, KT_MUTED);
        return;
    }
    if (v->layout.height > r.height) {
        top = step_row(&v->layout, selected) - r.height / 2;
        if (top > v->layout.height - r.height) top = v->layout.height - r.height;
        if (top < 0) top = 0;
    }
    step_graph_draw(&c, graph_left(&v->layout, r.width), -top, &v->graph, &v->layout, v->looks, selected);
}

/* ---- the steps ---------------------------------------------------------------- */

/* What a step that has not started is waiting for: the needs not done yet. */
static void step_waits(const struct app *app, const struct run_view *v, size_t at, char *out, size_t size) {
    const struct workflow_node *n = view_node(app, v, at);
    char names[256] = "";
    size_t i, total = 0, index = 0;
    for (i = 0; i < v->graph.count; i++) total += v->graph.needs[at][i] && !state_is(view_node(app, v, i), "succeeded");
    for (i = 0; i < v->graph.count; i++)
        if (v->graph.needs[at][i] && !state_is(view_node(app, v, i), "succeeded")) step_graph_name(names, sizeof(names), v->graph.id[i], index++, total);
    if (names[0] && (state_is(n, "queued") || state_is(n, "pending") || state_is(n, "ready"))) text_set(out, size, "waits for %s", names);
    else text_set(out, size, "%s", n->state);
}

/* When the step ran, against the whole run. */
static void step_bar(struct app *app, struct kt_rect r, const struct workflow_node *n, struct run_times t, struct kt_style tone) {
    long long span = t.end > t.start ? t.end - t.start : 1, end = n->completed >= n->started ? n->completed : t.end;
    int from = (int)((n->started - t.start) * (r.width - 1) / span), to = (int)((end - t.start) * (r.width - 1) / span), x;
    for (x = from; x <= to && x < r.width; x++) kt_put(&app->frame, r.x + x, r.y, app->ascii ? '=' : 0x2501, tone);
}

#define TIME_WIDTH 8

static void step_line(struct app *app, struct kt_rect r, const struct run_view *v, size_t at, int name, struct run_times t) {
    const struct workflow_node *n = view_node(app, v, at);
    const struct step_graph_look *look = &v->looks[at];
    int x = r.x + 4 + name, width = r.x + r.width - x;
    char text[288];
    kt_text(&app->frame, (struct kt_rect){r.x + 1, r.y, 1, 1}, look->mark, look->mark_style);
    if (n->started < 0 || width < TIME_WIDTH || state_is(n, "interrupted")) {
        step_waits(app, v, at, text, sizeof(text));
        if (width > 0) kt_text_aligned(&app->frame, (struct kt_rect){x, r.y, width, 1}, text, KT_ALIGN_LEFT, KT_MUTED);
        return;
    }
    format_duration((n->completed >= n->started ? n->completed : t.end) - n->started, text, sizeof(text));
    if (n->completed < n->started) clock_mark();
    kt_text_aligned(&app->frame, (struct kt_rect){x + width - TIME_WIDTH, r.y, TIME_WIDTH, 1}, text, KT_ALIGN_RIGHT, KT_BASE);
    if (width > TIME_WIDTH + 4) step_bar(app, (struct kt_rect){x, r.y, width - TIME_WIDTH - 1, 1}, n, t, look->mark_style);
}

static int name_width(const struct step_graph *g, int most) {
    size_t i;
    int width = 0;
    for (i = 0; i < g->count; i++) if (kt_text_width(g->id[i]) > width) width = kt_text_width(g->id[i]);
    return width < most ? width : most;
}

/* The first of count steps shown in rows, the selected one among them. */
static size_t first_shown(size_t count, size_t rows, size_t selected) {
    size_t top = selected >= rows / 2U ? selected - rows / 2U : 0;
    if (count <= rows) return 0;
    return top + rows > count ? count - rows : top;
}

/* One row a step, the selected one barred; rows that do not fit scroll with
 * the selection. */
static void run_steps(struct app *app, struct kt_rect r, const struct run_view *v, size_t selected, bool focused, struct run_times t) {
    size_t i, rows = r.height > 0 ? (size_t)r.height : 0, top = first_shown(v->graph.count, rows, selected);
    int name = name_width(&v->graph, r.width / 3);
    for (i = top; i < v->graph.count && i < top + rows; i++) {
        int y = r.y + (int)(i - top);
        if (i == selected) kt_text(&app->frame, (struct kt_rect){r.x, y, 1, 1}, app->ascii ? ">" : "\xe2\x96\x8c", focused ? KT_FOCUS : KT_FAINT);
        kt_text_aligned(&app->frame, (struct kt_rect){r.x + 3, y, name, 1}, v->graph.id[i], KT_ALIGN_LEFT, i == selected ? KT_STRONG : KT_BASE);
        step_line(app, (struct kt_rect){r.x, y, r.width, 1}, v, i, name, t);
    }
}

/* ---- the selected step --------------------------------------------------------- */

#define STEP_LABEL 11

static void run_next(struct app *app, size_t run) {
    char text[1536];
    run_next_text(app, run, text, sizeof(text));
    labelled_at(app, STEP_LABEL, "Next", text, run_needs_attention(app, run) ? KT_WARNING : KT_BASE);
    linef(app, "");
}

/* The heads the run created, one a row: "kill-dry-run-check (retired)"
 * says why one that is not listed in Work is gone. */
static void run_heads(struct app *app, size_t run) {
    const struct workflow_model *m = app->workflows;
    char text[TEXT + 64];
    size_t i, shown = 0;
    for (i = 0; i < m->head_count; i++) {
        const struct workflow_head *h = &m->heads[i];
        if (h->run != run) continue;
        snprintf(text, sizeof(text), "%s (%s)", h->branch, head_for_branch(app, h->branch) ? h->role : run_head_absence(app, h));
        if (!shown) linef(app, "");
        labelled_at(app, STEP_LABEL, shown++ ? "" : "Heads", text, KT_BASE);
    }
}

static void step_runs(struct app *app, const struct workflow_node *n) {
    char text[1024];
    if (n->head[0]) labelled_at(app, STEP_LABEL, "Branch", n->head, KT_BASE);
    snprintf(text, sizeof(text), "%s, attempt %u", n->profile[0] ? n->profile : n->kind, n->attempts);
    labelled_at(app, STEP_LABEL, n->profile[0] ? "Agent" : "Kind", text, KT_BASE);
    if (!n->exec.present) return;
    exec_model_text(&n->exec, state_is(n, "running"), text, sizeof(text));
    labelled_at(app, STEP_LABEL, "Model", text, KT_MUTED);
    exec_tokens_text(&n->exec, text, sizeof(text));
    labelled_at(app, STEP_LABEL, "Tokens", text, KT_BASE);
}

/* The selected step: where it ran, what it needs and what needs it. While
 * the page follows the run, what comes next for the run stands first. */
static void step_draw(struct app *app) {
    size_t run = work_run(app), at;
    struct run_view *v = run == SIZE_MAX ? NULL : calloc(1, sizeof(*v));
    char names[256];
    if (!v || !view_graph(app, run, v)) { free(v); return; }
    at = view_selected(app, v);
    if (!app->step_picked) run_next(app, run);
    step_runs(app, view_node(app, v, at));
    step_graph_names(&v->graph, at, false, names, sizeof(names));
    labelled_at(app, STEP_LABEL, "Needs", names[0] ? names : "nothing", KT_BASE);
    step_graph_names(&v->graph, at, true, names, sizeof(names));
    labelled_at(app, STEP_LABEL, "Needed by", names[0] ? names : "nothing", KT_BASE);
    run_heads(app, run);
    if (app->step_picked) { linef(app, ""); run_next(app, run); }
    free(v);
}

/* Where the recorded evidence goes under a summary of used rows: right
 * under it, or (at least five rows) at the bottom of r when the summary
 * leaves less. Returns its rows, 0 when there is no room or no record. */
static int evidence_place(const struct app *app, struct kt_rect r, size_t used, int *top) {
    int rows;
    *top = r.y + 2 + (int)(used < (size_t)r.height ? used : (size_t)r.height);
    rows = r.y + r.height - *top;
    if (rows < 5 && r.height > 12) { *top = r.y + r.height - 5; rows = 5; }
    return app->evidence && app->evidence->run[0] && rows >= 5 ? rows : 0;
}

/* The selected step's summary, then the recorded evidence in the rows left
 * (at least four). The two read as one text: PgDn first brings the rest of
 * a summary that does not fit into view, then pages through the evidence;
 * PgUp goes back the same way. */
static void run_evidence(struct app *app, struct kt_rect r, const struct workflow_node *node) {
    size_t *offset = &app->workspace->scroll[WORK_RUN], zero = 0, used, hidden, summary, record;
    char title[128];
    struct kt_canvas c;
    int top, rows, area;
    app->workspace->evidence_rows = 0;
    if (r.height < 2) return;
    snprintf(title, sizeof(title), "%.60s%s%s", node->id, dot(app), node->state);
    used = work_page_lines(app, (struct kt_rect){r.x, r.y + 1, r.width - 1, r.height - 1}, &zero, step_draw);
    rows = evidence_place(app, r, used, &top);
    area = rows ? top - r.y - 1 : r.height - 1;
    hidden = used > (size_t)area ? used - (size_t)area : 0;
    summary = *offset < hidden ? *offset : hidden;
    work_rule(app, r, title, false, summary < hidden ? "pgdn more" : "evidence");
    if (hidden) {
        kt_fill(&app->frame, (struct kt_rect){r.x, r.y + 1, r.width - 1, r.height - 1}, KT_BASE);
        (void)work_page_lines(app, (struct kt_rect){r.x, r.y + 1, r.width - 1, area}, &summary, step_draw);
    }
    app->workspace->evidence_rows = rows ? rows - 1 : area;
    if (!rows || !kt_canvas_view(&c, &app->frame, (struct kt_rect){r.x, top, r.width - 1, rows})) { *offset = summary; return; }
    record = *offset - summary;
    kt_fill(&app->frame, (struct kt_rect){r.x, top, r.width - 1, rows}, KT_BASE);
    native_workspace_evidence_text(app, &c, &record);
    *offset = summary + record;
}

/* ---- the page -------------------------------------------------------------------- */

/* Rows for the graph and the steps in room rows, leaving the selected step a
 * few. The steps give way first (they scroll), then the graph, which
 * a pane too short for both leaves out. */
static void run_rows(int room, const struct run_view *v, int *graph, int *steps) {
    int least = v->graph.count < 3U ? (int)v->graph.count : 3, left;
    *graph = v->placed ? v->layout.height : 1;
    if (*graph + 1 + least > room) *graph = room >= 12 ? room / 2 : 0;
    left = room - (*graph ? *graph + 1 : 0);
    *steps = (int)v->graph.count;
    if (*steps > left - 7) *steps = left - 7;
    if (*steps < least) *steps = least < left ? least : left;
}

/* Cards where the pane has room for them beside the rows below the graph,
 * else one line a step. */
#define CARD_WIDEST 26
static bool place_graph(struct run_view *v, int width, int room) {
    int card = 0, below = (int)v->graph.count + 10;
    size_t i;
    for (i = 0; i < v->graph.count; i++) {
        int name = kt_text_width(v->graph.id[i]) + 6, detail = kt_text_width(v->looks[i].detail) + 6;
        if (name > card) card = name;
        if (detail > card) card = detail;
    }
    if (width >= 50 && step_graph_place_cards(&v->graph, width, room - below, card < 16 ? 16 : card > CARD_WIDEST ? CARD_WIDEST : card, &v->layout)) return true;
    return step_graph_place(&v->graph, width, &v->layout);
}

static void run_view_draw(struct app *app, struct kt_rect r, struct run_view *v, bool focused) {
    size_t selected = view_selected(app, v), i;
    struct run_times times = view_times(app, v);
    int graph, steps, y;
    for (i = 0; i < v->graph.count; i++) {
        struct step_graph_look *look = &v->looks[i];
        look->mark = work_state_glyph(app, view_node(app, v, i)->state, &look->mark_style);
        look->style = view_node(app, v, i)->attempts ? KT_BASE : KT_MUTED;
        look->active = state_is(view_node(app, v, i), "running") && app->motion.timer;
        look->phase = kt_motion_phase(&app->motion, 1440);
        look->detail = view_node(app, v, i)->profile[0] ? view_node(app, v, i)->profile : view_node(app, v, i)->kind;
    }
    y = r.y + run_lead(app, r, v, times) + 1;
    if (app->workflow_stale || app->workflows->warning[0])
        kt_text(&app->frame, (struct kt_rect){r.x, y - 1, r.width - 1, 1}, app->workflow_stale ? "last good snapshot (stale)" : app->workflows->warning, KT_WARNING);
    v->placed = place_graph(v, r.width - 1, r.y + r.height - y);
    run_rows(r.y + r.height - y, v, &graph, &steps);
    if (graph) { run_graph(app, (struct kt_rect){r.x, y, r.width - 1, graph}, v, selected); y += graph + 1; }
    run_steps(app, (struct kt_rect){r.x, y, r.width - 1, steps}, v, selected, focused, times);
    y += steps + 1;
    if (y + 1 < r.y + r.height) run_evidence(app, (struct kt_rect){r.x, y, r.width, r.y + r.height - y}, view_node(app, v, selected));
}

void work_run_draw(struct app *app, struct kt_rect r, bool focused) {
    size_t run = work_run(app);
    struct run_view *v;
    if (run == SIZE_MAX) { statistics_wrap(&app->frame, r.x, r.y, r.width, r.height, KT_MUTED, "No run selected."); return; }
    run_show(app, run);
    v = calloc(1, sizeof(*v));
    if (v && view_graph(app, run, v)) run_view_draw(app, r, v, focused);
    else statistics_wrap(&app->frame, r.x, r.y, r.width, r.height, KT_MUTED, "This run has no steps to show.");
    free(v);
}
