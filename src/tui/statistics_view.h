#ifndef HYDRA_TUI_STATISTICS_VIEW_H
#define HYDRA_TUI_STATISTICS_VIEW_H
#include "internal.h"
#include "../hydra_statistics.h"

/* The Stats screen: its state, its pages and its filter (statistics*.c). */

struct statistics_view {
    struct hs_model *model;
    struct hs_filter filter;
    size_t selected, visible[HS_RUNS], count;
    size_t step_scroll;
    int back_view;
    unsigned metric_page;
    bool stale, detail, graph_open;
    char error[TEXT], selected_id[128];
    /* The run whose graph opens when the workflow read asked for arrives. */
    char graph_run[128];
    /* The head sessions page (statistics_sessions.c): whether it is shown
     * rather than workflow runs, whether that has been chosen (by the first
     * sample or the user), and its rows. */
    bool sessions, sessions_chosen;
    size_t session_rows[HS_SESSIONS], session_count, session_selected;
    char session_id[80];
    /* typing: the filter has the keys (statistics_input.c); evidence_focus:
     * the evidence beside the list has them; head_open: g showed a
     * session's head in Details, so Esc there comes back. received: when
     * the sample arrived, for the status line's freshness. */
    bool typing, evidence_focus, head_open;
    time_t received;
};
void statistics_show(struct app *app);
/* Stats actions from the binding table: whether one applies now, running
 * it, and the graph key's label for the page shown. */
bool statistics_applies(const struct app *app, enum key_action action);
void statistics_perform(struct app *app, enum key_action action);
const char *statistics_graph_label(const struct app *app);
const char *statistics_page_label(const struct app *app);
/* While the Stats filter is typed, text keys and paste edit it. */
bool statistics_typing(const struct app *app);
bool statistics_filter_event(struct app *app, const struct kt_event *e);
bool statistics_paste(struct app *app, const char *bytes, size_t length);
bool statistics_back(struct app *app);
bool render_statistics(struct app *app, unsigned frame, bool headless);
/* The head sessions page and what the two pages share (statistics_sessions.c). */
bool statistics_sessions_shown(const struct app *app);
void statistics_sessions_default(struct statistics_view *v);
void statistics_sessions_visible(struct app *app);
void statistics_sessions_move(struct app *app, int direction);
void statistics_select(struct app *app, size_t item);
void statistics_metrics_render(struct app *app, struct kt_canvas *c, struct kt_rect r);
bool statistics_init(struct app *app);
void statistics_destroy(struct app *app);
void statistics_visible(struct app *app);
int accept_statistics(struct app *app, FILE *input);
int load_statistics_fixture(struct app *app, const char *fixture);
void statistics_request(struct app *app);
void statistics_graph_arrived(struct app *app, bool ok);
void statistics_move(struct app *app, int direction);
void statistics_count(uint64_t value, bool known, char *out, size_t size);
int statistics_wrap(struct kt_canvas *c, int x, int y, int width, int rows, struct kt_style tone, const char *text);
void statistics_run_tokens(const struct hs_model *m, size_t run, char *out, size_t size);
void statistics_step_detail(struct kt_canvas *c, struct kt_rect r, const struct hs_model *m, const struct hs_step *s);
#endif
