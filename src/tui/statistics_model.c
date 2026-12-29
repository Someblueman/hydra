#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "statistics.h"
#include "../hydra_statistics.h"
#include "observations.h"
#include "statistics_view.h"
/* View state is caller-owned and independent of head/graph selection. */


static void statistics_runs_move(struct app *app, int direction);

bool statistics_init(struct app *app) {
    if (!app->statistics) {
        app->statistics = calloc(1, sizeof(*app->statistics));
        if (!app->statistics) return false;
        app->statistics->back_view = 7;
    }
    return true;
}

void statistics_destroy(struct app *app) {
    if (!app->statistics) return;
    free(app->statistics->model); free(app->statistics); app->statistics = NULL;
}

static void statistics_runs_visible(struct app *app) {
    struct statistics_view *v = app->statistics;
    size_t i, j;
    v->count = 0;
    if (app->fleet) {
        for (i = 0; i < app->model.host_count; i++) {
            const struct host_observation *h = &app->model.hosts[i];
            if (v->filter.query[0] && !strstr(h->name, v->filter.query)) continue;
            if (v->filter.attention && strcmp(h->state, "failed")) continue;
            v->visible[v->count++] = i;
        }
    } else if (v->model) {
        for (i = 0; i < v->model->run_count; i++) if (hs_matches(v->model, i, &v->filter)) {
            j = v->count++;
            while (j && v->model->runs[v->visible[j-1]].created < v->model->runs[i].created) {
                v->visible[j] = v->visible[j-1]; j--;
            }
            v->visible[j] = i;
        }
    }
    for (i = 0; i < v->count; i++) {
        const char *identity = app->fleet ? app->model.hosts[v->visible[i]].name : v->model->runs[v->visible[i]].id;
        if (!strcmp(identity, v->selected_id)) { v->selected = i; break; }
    }
    if (v->selected >= v->count) v->selected = v->count ? v->count - 1 : 0;
    /* A filter that hides every row keeps the selection for when it shows
     * again. */
    if (v->count) copy_text(v->selected_id, sizeof(v->selected_id), app->fleet ?
        app->model.hosts[v->visible[v->selected]].name : v->model->runs[v->visible[v->selected]].id);
}

/* The rows of both pages after a new sample or a changed filter. */
void statistics_visible(struct app *app) {
    statistics_runs_visible(app);
    statistics_sessions_visible(app);
}

/* Consumes the completed observation stream. */
int accept_statistics(struct app *app, FILE *input) {
    struct hs_model *next;
    if (!statistics_init(app)) { if (input) fclose(input); return -1; }
    next = input ? malloc(sizeof(*next)) : NULL;
    if (!input || !next || !hs_load(input, next)) {
        if (input) fclose(input);
        free(next); app->statistics->stale = true;
        copy_text(app->statistics->error, sizeof(app->statistics->error), "Statistics unavailable; last good sample retained");
        return -1;
    }
    fclose(input); free(app->statistics->model); app->statistics->model = next;
    statistics_sessions_default(app->statistics);
    /* A sample without remote steps has no cohorts page to stay on. */
    if (app->statistics->metric_page > HS_METRICS && !statistics_cohorts_recorded(next)) app->statistics->metric_page = 0;
    app->statistics->stale = false; app->statistics->error[0] = '\0';
    app->statistics->received = time(NULL);
    statistics_visible(app);
    return 0;
}

/* Deterministic rendering reads a recorded stream in place of the adapter. */
int load_statistics_fixture(struct app *app, const char *fixture) {
    if (app->fleet) { if (!statistics_init(app)) return -1; statistics_visible(app); return 0; }
    return accept_statistics(app, fopen(fixture, "r"));
}

/* Asks for a fresh sample without waiting for it: the view keeps the sample
 * it has until the new one arrives. */
void statistics_request(struct app *app) {
    if (!statistics_init(app)) return;
    if (app->fleet) { statistics_visible(app); return; }
    native_observations_request(app, OBSERVE_STATISTICS);
}

void statistics_move(struct app *app, int direction) {
    if (!app->statistics) return;
    if (statistics_sessions_shown(app)) statistics_sessions_move(app, direction);
    else statistics_runs_move(app, direction);
}

/* Moves an offset by one within [0, count). */
static void step(size_t *offset, size_t count, int direction) {
    if (direction > 0 && *offset + 1 < count) (*offset)++;
    if (direction < 0 && *offset) (*offset)--;
}

/* On the cohorts page the arrows move through the cohorts (step_scroll is
 * its selection). With the evidence focused they scroll its steps;
 * otherwise they move the selection, which the evidence beside the list
 * follows. */
static void statistics_runs_move(struct app *app, int direction) {
    struct statistics_view *v = app->statistics;
    if (statistics_cohorts_shown(app)) { step(&v->step_scroll, statistics_cohort_count(v), direction); return; }
    if (stats_evidence_focused(app)) { step(&v->step_scroll, HS_STEPS, direction); return; }
    step(&v->selected, v->count, direction);
    v->step_scroll = 0;
    if (!v->count) return;
    copy_text(v->selected_id, sizeof(v->selected_id), app->fleet ?
        app->model.hosts[v->visible[v->selected]].name : v->model->runs[v->visible[v->selected]].id);
}
