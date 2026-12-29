#ifndef HYDRA_TUI_LOOP_H
#define HYDRA_TUI_LOOP_H
#include "internal.h"

/* The interactive loop, its input and what waits inside it (loop.c, input.c). */

/* Headless fixtures replay keys through the interactive dispatcher. */
void headless_key(struct app *app, char key);
/* The interactive loop (loop.c) and what handlers use of it. */
extern const struct kt_app tui_app;
void tui_options(const struct app *app, struct kt_options *options);
int interactive_main(struct app *app);
void loop_service(struct app *app, bool request);
void input_event(struct app *app, const struct kt_event *e);
void input_paste(struct app *app, const char *bytes, size_t length, bool truncated);
/* A key for the views' own handlers, as bindings.c performs an action: a
 * character, or a named key (an arrow, a page key, Tab) with modifiers. */
void input_character(struct app *app, char key);
void input_named(struct app *app, uint32_t key);
enum modal_event { MODAL_STOPPED, MODAL_INPUT, MODAL_WOKE };
bool modal_push(struct app *app, const struct modal *modal);
void modal_pop(struct app *app);
enum modal_event modal_wait(struct app *app, struct kt_msg *msg);
struct terminal_loan { struct sigaction stop, interrupt, quit; bool lent, shield, stop_changed; };
bool terminal_lend(struct app *app, struct terminal_loan *loan, bool shield);
void terminal_await_enter(void);
bool terminal_return(struct app *app, struct terminal_loan *loan);
#endif
