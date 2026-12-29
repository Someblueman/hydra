#include "internal.h"
#include "run_text.h"
#include "work.h"
#include "epics.h"
#include "step_graph.h"
/* Work's Epic page: the epic in one line, the graph of its parts, a row for
 * each part, then the part picked and what comes next for it. */

struct epic_graph {
    struct step_graph graph;
    struct step_graph_layout layout;
    struct step_graph_look looks[STEP_GRAPH_STEPS];
    bool placed;
};

/* ---- words and marks ---------------------------------------------------------- */

/* A part's state in words, and the run state whose mark it gets. */
static const struct { const char *state, *words, *mark; } part_states[] = {
    {"waiting", "waits", "queued"}, {"ready", "next", "queued"}, {"planning", "being planned", "running"},
    {"proposed", "plan to approve", "waiting-approval"}, {"stopped", "planner stopped", "stale"},
    {"running", "running", "running"}, {"asking", "asks you", "waiting-approval"}, {"failed", "failed", "failed"},
    {"merging", "merging", "running"}, {"conflict", "conflict", "recovery-required"}, {"done", "done", "succeeded"}};

static const char *part_words(const struct epic_row *p, const char **mark) {
    size_t i;
    for (i = 0; i < sizeof(part_states) / sizeof(part_states[0]); i++)
        if (!strcmp(p->state, part_states[i].state)) { *mark = part_states[i].mark; return part_states[i].words; }
    *mark = "queued";
    return p->state;
}

static const char *epic_words(const struct epic_view *e, const char **mark) {
    static const struct { const char *state, *words, *mark; } states[] = {
        {"proposed", "waits for your approval", "waiting-approval"}, {"changed", "a new version waits for your approval", "waiting-approval"},
        {"paused", "paused", "queued"}, {"finished", "ready to land", "succeeded"}, {"landed", "landed", "succeeded"}};
    size_t i;
    for (i = 0; i < sizeof(states) / sizeof(states[0]); i++)
        if (!strcmp(e->state, states[i].state)) { *mark = states[i].mark; return states[i].words; }
    *mark = epic_asks(e) == EPIC_ASKS_HELP ? "recovery-required" : "running";
    return epic_asks(e) == EPIC_ASKS_HELP ? "needs you" : "running";
}

/* ---- the graph --------------------------------------------------------------------- */

static bool build_graph(struct app *app, const struct epic_view *e, struct epic_graph *g) {
    struct step_graph_item items[EPIC_PARTS];
    size_t i;
    for (i = 0; i < e->count; i++) items[i] = (struct step_graph_item){e->part[i].id, e->part[i].needs, false};
    if (!step_graph_build(&g->graph, items, e->count)) return false;
    for (i = 0; i < g->graph.count; i++) {
        const struct epic_row *p = &e->part[g->graph.item[i]];
        struct step_graph_look *look = &g->looks[i];
        const char *mark;
        look->detail = part_words(p, &mark);
        look->mark = work_state_glyph(app, mark, &look->mark_style);
        look->style = !strcmp(mark, "queued") ? KT_MUTED : KT_BASE;
        look->active = !strcmp(p->state, "running") && app->motion.timer;
        look->phase = kt_motion_phase(&app->motion, 1440);
    }
    return true;
}

/* Cards where they fit above the rows of the parts, else one line a part. */
static void place_graph(struct epic_graph *g, int width, int room) {
    int card = 16;
    size_t i;
    for (i = 0; i < g->graph.count; i++) {
        int name = kt_text_width(g->graph.id[i]) + 6, detail = kt_text_width(g->looks[i].detail) + 6;
        if (name > card) card = name;
        if (detail > card) card = detail;
    }
    if (card > 26) card = 26;
    g->placed = (width >= 50 && step_graph_place_cards(&g->graph, width, room, card, &g->layout)) || step_graph_place(&g->graph, width, &g->layout);
}

static int graph_right(const struct step_graph_layout *l) {
    size_t i;
    int right = 0;
    for (i = 0; i < l->slot_count; i++) if (l->slots[i].x + l->slots[i].width > right) right = l->slots[i].x + l->slots[i].width;
    return right;
}

static int part_top(const struct step_graph_layout *l, size_t at) {
    size_t i;
    for (i = 0; i < l->slot_count; i++) if (!l->slots[i].via && l->slots[i].step == at) return l->slots[i].y;
    return 0;
}

/* The whole graph; one taller than r keeps the picked part in it. */
static void draw_graph(struct app *app, struct kt_rect r, const struct epic_graph *g, size_t at) {
    struct kt_canvas c;
    int top = 0, left = 0;
    if (!kt_canvas_view(&c, &app->frame, r)) return;
    if (!g->placed) {
        kt_text_aligned(&c, (struct kt_rect){0, 0, r.width, 1}, "The graph needs a wider pane (z)", KT_ALIGN_LEFT, KT_MUTED);
        return;
    }
    if (g->layout.height > r.height) {
        top = part_top(&g->layout, at) - r.height / 2;
        if (top > g->layout.height - r.height) top = g->layout.height - r.height;
        if (top < 0) top = 0;
    }
    if (g->layout.cards) left = (r.width - graph_right(&g->layout)) / 2;
    step_graph_draw(&c, left, -top, &g->graph, &g->layout, g->looks, at);
}

/* ---- the rows ------------------------------------------------------------------------- */

static int lead(struct app *app, struct kt_rect r, const struct epic_view *e) {
    struct kt_style tone;
    const char *mark, *words = epic_words(e, &mark);
    char text[256], goal[96] = "";
    /* How far the goal itself is, by the commands the user approved for it. */
    if (e->goal_total && !strcmp(e->goal_measured, "never")) text_set(goal, sizeof(goal), "%sgoal not measured yet", dot(app));
    else if (e->goal_total)
        text_set(goal, sizeof(goal), "%sgoal: %u of %u pass%s", dot(app), e->goal_pass, e->goal_total, strcmp(e->goal_measured, "current") ? " (earlier commit)" : "");
    text_set(text, sizeof(text), "%s%s%s%s%u of %zu done%s", e->id, dot(app), words, dot(app), e->done, e->count, goal);
    kt_text(&app->frame, (struct kt_rect){r.x, r.y, 1, 1}, work_state_glyph(app, mark, &tone), tone);
    kt_text_aligned(&app->frame, (struct kt_rect){r.x + 2, r.y, r.width - 3, 1}, text, KT_ALIGN_LEFT, KT_STRONG);
    if (r.height < 2) return 1;
    kt_text_aligned(&app->frame, (struct kt_rect){r.x + 2, r.y + 1, r.width - 3, 1}, e->goal, KT_ALIGN_LEFT, KT_MUTED);
    return 2;
}

static int name_width(const struct epic_view *e, int limit) {
    size_t i;
    int width = 0;
    for (i = 0; i < e->count; i++) if (kt_text_width(e->part[i].id) > width) width = kt_text_width(e->part[i].id);
    return width < limit ? width : limit;
}

static void draw_row(struct app *app, struct kt_rect r, const char *id, const struct step_graph_look *look, int name, bool picked) {
    kt_text(&app->frame, (struct kt_rect){r.x + 1, r.y, 1, 1}, look->mark, look->mark_style);
    kt_text_aligned(&app->frame, (struct kt_rect){r.x + 3, r.y, name, 1}, id, KT_ALIGN_LEFT, picked ? KT_STRONG : KT_BASE);
    if (name + 5 < r.width)
        kt_text_aligned(&app->frame, (struct kt_rect){r.x + 5 + name, r.y, r.width - 5 - name, 1}, look->detail, KT_ALIGN_LEFT, KT_MUTED);
}

static void draw_rows(struct app *app, struct kt_rect r, const struct epic_view *e, const struct epic_graph *g, size_t at, bool focused) {
    size_t i, rows = (size_t)r.height, top = at >= rows ? at - rows + 1U : 0;
    int name = name_width(e, r.width / 2);
    for (i = top; i < e->count && i < top + rows; i++) {
        struct kt_rect row = {r.x, r.y + (int)(i - top), r.width, 1};
        size_t place = step_graph_position(&g->graph, i);
        if (place != SIZE_MAX) draw_row(app, row, e->part[i].id, &g->looks[place], name, i == at);
        if (i == at) kt_text(&app->frame, (struct kt_rect){row.x, row.y, 1, 1}, app->ascii ? ">" : "\xe2\x96\x8c", focused ? KT_FOCUS : KT_FAINT);
    }
}

/* ---- the picked part --------------------------------------------------------------------- */

#define PART_LABEL 11

static void next_step(struct app *app, const struct epic_view *e) {
    static const enum key_action keys[] = {KEY_EPIC_APPROVE, KEY_EPIC_READ, KEY_EPIC_LAND, KEY_EPIC_RETRY, KEY_EPIC_PAUSE};
    static const char *const words[] = {"Approve the epic and run it", "Read every plan", "Land it in your branch", "Run the part's plan again", NULL};
    bool goes_on = !strcmp(e->state, "paused") || epic_asks(e) == EPIC_ASKS_HELP;
    size_t i;
    linef(app, "");
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (epic_key_applies(app, keys[i]))
            choice_row(app, keys[i], words[i] ? words[i] : goes_on ? "Go on with the epic" : "Pause: start nothing new", 1);
}

static void part_draw(struct app *app) {
    const struct epic_view *e = epic_selected(app);
    const struct epic_row *p;
    struct epic_graph *g;
    char names[256];
    size_t at;
    if (!e) return;
    p = &e->part[epic_part_shown(app, e)];
    labelled_at(app, PART_LABEL, "Next", p->next, !strcmp(p->state, "failed") || !strcmp(p->state, "conflict") ? KT_WARNING : KT_BASE);
    g = calloc(1, sizeof(*g));
    if (g && build_graph(app, e, g) && (at = step_graph_position(&g->graph, (size_t)(p - e->part))) != SIZE_MAX) {
        step_graph_names(&g->graph, at, false, names, sizeof(names));
        labelled_at(app, PART_LABEL, "Needs", names[0] ? names : "nothing", KT_BASE);
        step_graph_names(&g->graph, at, true, names, sizeof(names));
        labelled_at(app, PART_LABEL, "Needed by", names[0] ? names : "nothing", KT_BASE);
    }
    free(g);
    if (p->branch[0]) labelled_at(app, PART_LABEL, "Planned in", p->branch, KT_BASE);
    if (p->worker[0]) labelled_at(app, PART_LABEL, "Branch", p->worker, KT_BASE);
    if (p->host[0]) labelled_at(app, PART_LABEL, "Runs on", strcmp(p->host, "any") ? p->host : "any computer that is free", KT_BASE);
    next_step(app, e);
}

/* ---- the page ------------------------------------------------------------------------------- */

static void page_draw(struct app *app, struct kt_rect r, const struct epic_view *e, struct epic_graph *g, bool focused) {
    size_t at = epic_part_shown(app, e);
    int y = r.y + lead(app, r, e) + 1, bottom = r.y + r.height, rows = (int)e->count, graph;
    place_graph(g, r.width - 1, bottom - y - rows - 9);
    graph = g->placed ? g->layout.height : 1;
    /* The rows and the picked part keep at least a few lines each. */
    if (graph > bottom - y - 10) graph = bottom - y - 10;
    if (graph > 0) { draw_graph(app, (struct kt_rect){r.x, y, r.width - 1, graph}, g, step_graph_position(&g->graph, at)); y += graph + 1; }
    if (rows > bottom - y - 6) rows = bottom - y - 6;
    if (rows > 0) { draw_rows(app, (struct kt_rect){r.x, y, r.width - 1, rows}, e, g, at, focused); y += rows + 1; }
    if (y + 1 >= bottom) return;
    work_rule(app, (struct kt_rect){r.x, y, r.width, bottom - y}, e->part[at].id, false, NULL);
    (void)work_page_lines(app, (struct kt_rect){r.x, y + 1, r.width - 1, bottom - y - 1}, &app->workspace->scroll[WORK_EPIC], part_draw);
}

void epic_page_draw(struct app *app, struct kt_rect r, bool focused) {
    const struct epic_view *e = epic_selected(app);
    struct epic_graph *g = e && e->count ? calloc(1, sizeof(*g)) : NULL;
    if (g && build_graph(app, e, g)) page_draw(app, r, e, g, focused);
    free(g);
}
