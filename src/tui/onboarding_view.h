#ifndef HYDRA_TUI_ONBOARDING_VIEW_H
#define HYDRA_TUI_ONBOARDING_VIEW_H
#include "internal.h"

/* The onboarding view as the other screens see it (onboarding_*.c). */

/* Onboarding operator view (H5): onboarding_flow.c, onboarding_render.c,
 * onboarding_model.c, onboarding_text.c and onboarding_form.c. A layer over
 * the Hosts tab like setup; every action is a `hydra fleet ...` child. */
bool native_onboarding_active(const struct app *app);
void native_onboarding_open(struct app *app);
/* Text for a form's field and pastes; false for a key the binding table
 * takes (the page's own keys, Esc, the agent-layer chords). */
bool native_onboarding_text(struct app *app, const struct kt_event *e);
void native_onboarding_paste(struct app *app, const char *bytes, size_t length);
/* The page's keys from the binding table: the chain of its screen, whether
 * a key applies there, what it does, the labels that follow the screen, and
 * Esc (a step back, or cancelling a command that runs). */
enum key_chain_id native_onboarding_chain(const struct app *app);
bool native_onboarding_applies(const struct app *app, enum key_action action, bool *applies);
bool native_onboarding_perform(struct app *app, enum key_action action);
void native_onboarding_labels(const struct app *app, struct kt_binding *rows);
void native_onboarding_back(struct app *app);
void native_onboarding_tick(struct app *app);
void native_onboarding_render(struct app *app);
void native_onboarding_destroy(struct app *app);
/* Headless: open the view on recorded envelopes (an export, optionally an
 * intent/status envelope) at a named screen; no child runs. */
int native_onboarding_fixture(struct app *app, const char *export_file, const char *intent_file, const char *screen);
/* Headless: one line per listed row (candidate_id, target, status, typed
 * state, source, platform) for comparison with the CLI's JSON. */
void native_onboarding_dump(struct app *app, FILE *out);
#endif
