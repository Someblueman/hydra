#ifndef HYDRA_TUI_SETTINGS_PAGE_H
#define HYDRA_TUI_SETTINGS_PAGE_H
#include "internal.h"

/* What is set and how it is changed (settings.c), the fifth screen. read asks
 * the CLI again; load takes a recorded document; restore applies the control
 * centre's own saved settings, but not the theme when an option named one. */
void settings_read(struct app *app);
void settings_tick(struct app *app);
bool settings_load(struct app *app, const char *path);
void settings_destroy(struct app *app);
void settings_restore(struct app *app, bool theme);
void settings_render(struct app *app);
bool settings_applies(const struct app *app);
bool settings_perform(struct app *app, enum key_action action);
void settings_click(struct app *app, size_t item, unsigned button);
void settings_subject(const struct app *app, char *out, size_t size);
const char *settings_change_label(const struct app *app);
#endif
