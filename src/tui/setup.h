#ifndef HYDRA_TUI_SETUP_H
#define HYDRA_TUI_SETUP_H
#include "internal.h"

/* Remote setup as the other screens see it (setup_*.c). */

struct native_setup;
/* Remote setup (U10): setup_flow.c, setup_hosts.c, setup_render.c and
 * setup_capture.c. The flow shows in the Hosts detail pane, its approvals
 * and its form as modals; every mutation is a `hydra remote ...` child. */
struct native_setup *native_setup_state(struct app *app);
bool native_setup_active(const struct app *app);
void native_setup_open_form(struct app *app);
void native_setup_resume(struct app *app, const char *name);
/* Hosts tab e / x on an unfinished setup record (index into records). */
void native_setup_edit(struct app *app, size_t record);
void native_setup_remove(struct app *app, size_t record);
void native_setup_event(struct app *app, const struct kt_event *e);
void native_setup_paste(struct app *app, const char *bytes, size_t length);
void native_setup_tick(struct app *app);
void native_setup_sweep_tick(struct app *app);
void native_setup_hosts_refresh(struct app *app);
void native_setup_render(struct app *app);
void native_setup_modal(struct app *app);
/* The binding table's setup actions, as hosts_perform runs them. */
bool native_setup_applies(const struct app *app, enum key_action action);
void native_setup_perform(struct app *app, enum key_action action);
const char *native_setup_label(const struct app *app, enum key_action action);
bool native_setup_modal_open(const struct app *app);
/* The flow closes; a step that runs keeps running. */
void native_setup_close(struct app *app);
void native_setup_destroy(struct app *app);
int setup_terminal_handoff(struct app *app, char *const argv[], const char *step);
#endif
