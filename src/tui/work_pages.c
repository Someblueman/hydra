#include "internal.h"
#include "outline.h"
#include "plan_view.h"
#include "run_text.h"
#include "work.h"
#include "attention.h"
#include "inbox.h"
#include "epics.h"
/* The side pane's pages: Details (always), Plan (a head with a plan) and Run
 * (a run, or a head a run created) and Epic (a head of an epic). Details and Plan (plan_page.c) are text
 * that scrolls; Run (run_page.c) and Epic (epic_page.c) keep their graph in place. Every
 * action a page offers is a key in the footer and goes through
 * plan_actions.c or the run controls. */


/* Draws with the line-based renderers into r, scrolled by *scroll rows; a
 * scroll past the end comes back to the last full page. Returns the rows
 * the text takes. */
size_t work_page_lines(struct app *app, struct kt_rect r, size_t *scroll, void (*draw)(struct app *)) {
    struct kt_canvas saved = app->frame, view;
    int x = app->content_x, width = app->content_width, line = app->line, limit = app->limit, tone = app->tone;
    size_t total, asked;
    if (r.width < 1 || r.height < 1 || !kt_canvas_view(&view, &saved, r)) return 0;
    app->frame = view;
    app->content_x = 0; app->content_width = r.width;
    if (*scroll > 100000U) *scroll = 100000U;
    do {
        asked = *scroll;
        app->line = -(int)asked; app->limit = r.height + 100000;
        draw(app);
        total = (size_t)(app->line + (int)asked);
        if (asked + (size_t)r.height > total) *scroll = total > (size_t)r.height ? total - (size_t)r.height : 0U;
        if (*scroll != asked) kt_clear(&app->frame, KT_BASE);
    } while (*scroll != asked);
    app->frame = saved;
    app->content_x = x; app->content_width = width; app->line = line; app->limit = limit; app->tone = tone;
    return total;
}

/* ---- Details -------------------------------------------------------------- */

static void details_draw(struct app *app) { render_head_detail(app); }

/* ---- the plan and run of the selection -------------------------------------- */

/* A published plan for the head that is not on screen yet (Plan ready). */
bool work_head_plan_ready(const struct app *app, const struct head *h) {
    size_t i;
    if (!h || !app->inbox || app->fleet) return false;
    if (app->plan && !strcmp(app->plan->proposal_head, h->branch) && app->plan->state != PLAN_RETURNED) return false;
    for (i = 0; i < app->inbox->plan_count; i++) if (!strcmp(app->inbox->plans[i].branch, h->branch)) return true;
    return false;
}

/* The branch that holds the result of the latest finished run the selected
 * head launched, which can land; false when there is none, or no single one. */
bool work_land_worker(const struct app *app, char *out, size_t size) {
    const struct head *h = selected_head((struct app *)app);
    const struct workflow_model *m = app->workflows;
    size_t i, run = SIZE_MAX, index;
    if (!h || !m || app->fleet) return false;
    index = (size_t)(h - app->model.heads);
    for (i = 0; i < m->run_count; i++)
        if (run_owner_head(app, i) == index && !strcmp(m->runs[i].state, "succeeded") &&
            (run == SIZE_MAX || strcmp(m->runs[i].created, m->runs[run].created) > 0)) run = i;
    return run != SIZE_MAX && run_result_branch(app, run, out, size) && !epic_holds(app, out) && head_for_branch(app, out);
}

/* Whether the plan on screen is this head's: one imported from files belongs
 * to whichever head is selected. */
bool plan_mine(const struct app *app, const struct head *h) {
    const struct native_plan *p = app->plan;
    return p && h && (!p->proposal_head[0] || !strcmp(p->proposal_head, h->branch));
}

/* The run the head's plan launched most recently, for review and status. */
const char *work_plan_run(const struct app *app) {
    const struct head *h = selected_head((struct app *)app);
    size_t run;
    if (!h || !app->workflows) return NULL;
    if (plan_mine(app, h) && app->plan->launched_run[0]) return app->plan->launched_run;
    run = latest_run_where(app, (size_t)(h - app->model.heads), false);
    return run == SIZE_MAX ? NULL : app->workflows->runs[run].id;
}

/* ---- dispatch -------------------------------------------------------------- */

void work_page_draw(struct app *app, int page, struct kt_rect r, bool focused) {
    if (page == WORK_RUN) work_run_draw(app, r, focused);
    else if (page == WORK_EPIC) epic_page_draw(app, r, focused);
    else if (page == WORK_PLAN) work_page_lines(app, r, &app->workspace->scroll[WORK_PLAN], work_plan_draw);
    else work_page_lines(app, r, &app->workspace->scroll[WORK_DETAILS], details_draw);
}

/* Whether the evidence of the selected run step is wanted: the Run page is on screen. */
bool work_run_shown(const struct app *app) {
    return app->view == 7 && app->workspace && work_page_shown(app, !(app->workspace->merged || app->workspace->compact)) == WORK_RUN &&
        !(app->workspace->compact && app->workspace->layout.focus == WORK_PANE_LIST);
}
