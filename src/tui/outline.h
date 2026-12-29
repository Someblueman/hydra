#ifndef HYDRA_TUI_OUTLINE_H
#define HYDRA_TUI_OUTLINE_H
#include "internal.h"

/* Work outline (outline.c): heads the user started, the runs they launched
 * and the heads each run created. */
enum outline_kind { OUTLINE_HEAD, OUTLINE_RUN, OUTLINE_RETIRED, OUTLINE_TASK };
struct outline_row { enum outline_kind kind; size_t head, run, record; int depth; bool open; };
#define OUTLINE_ROWS (MAX_HEADS + WF_RUNS + WF_HEADS + MAX_TASKS)
struct work_counts { size_t heads, run_heads, running, attention, remote; };
bool head_headless(const struct head *h);
size_t head_owner_run(const struct app *app, const struct head *h, size_t *record);
size_t run_owner_head(const struct app *app, size_t run);
const struct workflow_node *head_step(const struct app *app, const struct head *h);
bool head_needs_attention(const struct app *app, const struct head *h);
bool run_needs_attention(const struct app *app, size_t run);
void work_counts(const struct app *app, struct work_counts *n);
bool run_expanded(const struct app *app, size_t run);
void run_set_expanded(struct app *app, size_t run, bool expand);
size_t outline_build(struct app *app, struct outline_row *rows, size_t capacity);
size_t outline_position(const struct app *app, const struct outline_row *rows, size_t count);
void outline_select(struct app *app, const struct outline_row *row);
void outline_move(struct app *app, int direction);
bool outline_toggle(struct app *app, int direction);
bool text_matches(const char *text, const char *search);
#endif
