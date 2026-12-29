#ifndef HYDRA_TUI_ACTIONS_H
#define HYDRA_TUI_ACTIONS_H
#include "internal.h"

/* Actions, their results, and the dialogs that ask for them (actions.c, action_capture.c, forms.c). */

int prompt_text(struct app *app, const char *prompt, char *buffer, size_t size);
/* Dialogs (forms.c): each waits for its answer. A question's default button
 * is Cancel; a form returns 0 when submitted and -1 when cancelled. */
bool dialog_confirm(struct app *app, const char *title, const char *body, const char *accept, bool destructive);
int dialog_form_body(struct app *app, const char *title, const char *body, struct kt_field *fields, size_t count);
void dialogs_draw(struct app *app);
/* Runs a kettle modal until final() accepts its result: that result, or -1
 * when it was closed, cancelled or the program is ending. */
typedef bool (*dialog_final_fn)(int result);
int dialog_run(struct app *app, const struct kt_modal *dialog, dialog_final_fn final);
int run_captured(struct app *app, char *const argv[], char *out, size_t size, long budget_ms);
void action_capture_reap(struct app *app);
void remove_heads_action(struct app *app);
void new_task_action(struct app *app);
void new_task_attach(struct app *app);
/* Starts a task in a project on a host: asks which of its agents and for what,
 * then registers the project there and starts the head. agent, or NULL, is
 * the one to offer first. True once the host reported the head started. */
bool new_task_on(struct app *app, const char *host, const char *project, const char *agent);
void group_marked_action(struct app *app);
void palette_open(struct app *app);
/* Whether the command list names a key's action; the others only move. */
bool command_listed(enum key_action action);
void fleet_action(struct app *app);
void show_result(struct app *app, const char *title, const char *text);
/* Outcomes of in-app actions (actions.c): a toast for one that finished, the
 * session list of those that did not, and that list in the output viewer. */
void toast(struct app *app, enum kt_toast_kind kind, const char *text);
void action_failed(struct app *app, const char *title, const char *output);
void actions_failed_show(struct app *app);
#endif
