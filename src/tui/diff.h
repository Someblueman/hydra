#ifndef HYDRA_TUI_DIFF_H
#define HYDRA_TUI_DIFF_H
#include "internal.h"

/* What a head changed (diff_page.c), over Work: opened on the selection,
 * drawn, its keys, the text of a note being written there. */
bool diff_applies(const struct app *app);
void diff_open(struct app *app);
void diff_render(struct app *app);
void diff_status(const struct app *app, char *out, size_t size);
void diff_tick(struct app *app, bool request);
void diff_reread(struct app *app);
void diff_destroy(struct app *app);
void diff_notes_typed(struct app *app, const char *branch);
bool diff_action_applies(const struct app *app, enum key_action action);
bool diff_perform(struct app *app, enum key_action action);
void diff_click(struct app *app, size_t item, unsigned button);
bool diff_writing(const struct app *app);
bool diff_text_event(struct app *app, const struct kt_event *e);
bool diff_text_paste(struct app *app, const char *bytes, size_t length);
/* Opens the page on a recorded `hydra tui --diff-data` document. */
bool diff_page_load(struct app *app, const char *branch, const char *path);
#endif
