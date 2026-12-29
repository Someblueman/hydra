#ifndef HYDRA_TUI_SETUP_INTERNAL_H
#define HYDRA_TUI_SETUP_INTERNAL_H
#include "setup_flow.h"
#include <stdbool.h>

/* What the flow of Remote setup (setup_flow.c) and its keys (setup_keys.c)
 * share. */

struct setup_argv { char *argv[SETUP_ARG_MAX + 8]; size_t count; };
void setup_argv_add(struct setup_argv *a, const char *word);
void setup_notice(struct native_setup *s, const char *text);
bool setup_job_start(struct native_setup *s, enum setup_job kind, const struct setup_argv *a, const char *step);
void setup_status_start(struct app *app, struct native_setup *s, enum setup_job kind);
void setup_inspect_start(struct app *app, struct native_setup *s, const char *word);
void setup_guided_start(struct app *app, struct native_setup *s, bool first);
bool setup_handoff_prepare(struct native_setup *s);
void setup_handoff_start(struct app *app, struct native_setup *s);
void setup_show_held(const struct app *app, struct native_setup *s);
void setup_close_flow(struct app *app, struct native_setup *s);
const struct setup_record *setup_find_record(const struct native_setup *s, const char *name);
void setup_submit_form(struct app *app, struct native_setup *s);
void setup_approve(struct app *app, struct native_setup *s);
void setup_decline_removal(struct app *app, struct native_setup *s);
void setup_modal_message(struct app *app, struct native_setup *s, const struct kt_msg *msg);

#endif
