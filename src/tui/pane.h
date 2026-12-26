#ifndef HYDRA_TUI_PANE_H
#define HYDRA_TUI_PANE_H
#include "internal.h"
/* A pane: its titled rule on row y, content from row body to bottom. */
struct pane { int x, y, width, bottom, body; bool focused; };
const char *glyph(const struct app *app, const char *utf8, const char *ascii);
/* A section's name and count at `indent` columns into the pane. */
void pane_heading(struct app *app, const struct pane *p, int indent, int y, const char *name, size_t count);
/* The pane's rule as its pages' names, the active one lit. */
void pane_strip(struct app *app, const struct pane *p, const char *const names[], size_t count, size_t active);
/* A note at the rule's right end, where the pane has the width. */
void pane_note(struct app *app, const struct pane *p, const char *note);
/* The shared text helpers write into the pane's content from here on. */
void pane_content(struct app *app, const struct pane *p);
/* Sets a list that stands beside its detail on the sunken surface. */
void pane_sink(struct app *app, const struct pane *p);
#endif
