#ifndef HYDRA_TUI_WORK_H
#define HYDRA_TUI_WORK_H
#include "internal.h"
#include "../kettle/workspace.h"

/* The Work screen: its panes, its pages and the selection between them (work*.c, run_page.c, plan_page.c). */

struct native_terminal;
/* Work (view 7): the list of heads and runs, the selected head's
 * conversation and a side pane of pages (work.c). The layout's leaves are the
 * list (pane 1), the conversation (3) and the side pane (4); below 120
 * columns the conversation's pane shows the side pane's pages too, and below
 * 70x20 one pane fills the screen. chosen is the page the user picked for
 * the selection named by chosen_for, or -1 for that selection's default. */
enum work_page { WORK_CONVERSATION, WORK_DETAILS, WORK_PLAN, WORK_RUN, WORK_EPIC, WORK_PAGES };
enum { WORK_PANE_LIST = 1, WORK_PANE_CONVERSATION = 3, WORK_PANE_SIDE = 4 };
struct native_workspace {
    struct kt_workspace layout;
    /* Two agents side by side in the conversation's pane: the first of
     * the two leaves and the terminal slot each shows. */
    struct { int first; size_t slots[2]; } agents;
    int chosen;
    char chosen_for[TEXT + 32];
    size_t scroll[WORK_PAGES], list_top;
    /* Where the last frame drew each page's name, for clicks. */
    struct work_page_hit { int x, y, width, page; } page_hits[8];
    size_t page_hit_count;
    /* Rows of recorded evidence the Run page showed: PgUp/PgDn page by it. */
    int evidence_rows;
    /* A run selected only because nothing else was listed: the first head
     * to arrive takes the selection from it. */
    bool run_auto;
    bool zoom, compact, merged, dragged;
};
bool native_workspace_init(struct app *app);
void native_workspace_destroy(struct app *app);
bool work_render(struct app *app, unsigned frame, bool headless);
void work_frame_mode(struct app *app);
void work_arrange(struct app *app, struct kt_rect area);
/* The pages: which apply to the selection, the one each pane shows (side:
 * the side pane, else the shared pane), the user's choice and [ ]. */
bool work_page_available(const struct app *app, int page);
int work_page_shown(const struct app *app, bool side);
int work_page(const struct app *app);
int work_focused_page(const struct app *app);
void work_set_page(struct app *app, int page);
void work_page_step(struct app *app, int direction);
void work_pane_step(struct app *app, int direction);
void work_focus_list(struct app *app);
void work_focus_page(struct app *app, int page);
void work_focus_conversation(struct app *app);
/* The selection moved: its pages start at the top and its output is read. */
void work_selection_changed(struct app *app);
/* A notice that holds only for the selection and page shown now: it is
 * cleared when the selection, the page or the screen changes, unless another
 * notice has replaced it. */
void work_selection_notice(struct app *app, const char *text);
void work_selection_notice_clear(struct app *app);
void work_open(struct app *app, int page);
bool work_back(struct app *app);
enum key_chain_id work_chain(const struct app *app);
bool work_perform(struct app *app, enum key_action action);
bool work_applies(const struct app *app, enum key_action action, bool *applies);
const char *work_open_label(const struct app *app);
void work_mouse(struct app *app, unsigned button, int x, int y, bool release);
void work_page_hits_clear(struct app *app);
void work_page_hit(struct app *app, int page, int x, int y, int width);
bool work_page_click(struct app *app, int x, int y);
void work_rule(struct app *app, struct kt_rect r, const char *title, bool focused, const char *note);
/* The list (work_list.c), its glyphs, and whether remote work is listed. */
void work_list_draw(struct app *app, struct kt_rect r, bool focused);
const char *work_head_glyph(const struct app *app, const struct head *h, struct kt_style *tone);
const char *work_task_glyph(const struct app *app, const struct task_observation *t, struct kt_style *tone);
const char *work_state_glyph(const struct app *app, const char *state, struct kt_style *tone);
/* The conversation (work_conversation.c). */
const struct head *work_output_head(struct app *app);
struct native_terminal *work_terminal(struct app *app);
bool work_preview_wanted(struct app *app);
void work_conversation_note(struct app *app, bool focused, char *out, size_t size);
void work_conversation_draw(struct app *app, struct kt_rect r, bool focused);
void work_agent_draw(struct app *app, struct kt_rect r, struct native_terminal *t, bool focused);
/* The side pane's pages (work_pages.c, plan_page.c, run_page.c) and what the
 * Plan and Run pages act on. work_page_lines draws scrolling text. */
void work_page_draw(struct app *app, int page, struct kt_rect r, bool focused);
size_t work_page_lines(struct app *app, struct kt_rect r, size_t *scroll, void (*draw)(struct app *));
void work_plan_draw(struct app *app);
void work_run_draw(struct app *app, struct kt_rect r, bool focused);
void run_show(struct app *app, size_t run);
void run_step_move(struct app *app, int direction);
void run_step_open(struct app *app);
size_t work_run(const struct app *app);
bool work_run_shown(const struct app *app);
bool work_head_plan_ready(const struct app *app, const struct head *h);
bool work_land_worker(const struct app *app, char *out, size_t size);
bool plan_mine(const struct app *app, const struct head *h);
const char *work_plan_run(const struct app *app);
void work_land(struct app *app);
struct native_terminal *native_workspace_terminal(struct app *app, int pane);
void native_workspace_sync_terminal(struct app *app);
struct native_terminal *native_workspace_current(struct app *app);
void native_workspace_input_check(struct app *app, const struct native_terminal *typing);
void native_workspace_show_terminal(struct app *app, bool focus);
void native_workspace_split_agents(struct app *app);
void native_workspace_evidence_text(struct app *app, struct kt_canvas *c, size_t *scroll);
#endif
