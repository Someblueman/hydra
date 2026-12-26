#ifndef HYDRA_TUI_PEN_H
#define HYDRA_TUI_PEN_H
#include "internal.h"
/* A scrolled, word-wrapped body between fixed title and footer rows: rows
 * are counted from its start, the first `skip` are not drawn, and `more`
 * says that some did not fit. */
struct pen { struct app *app; size_t row, skip; int top, bottom; bool more; };
/* From the current line to `footer` rows above the content's end. */
void pen_begin(struct pen *p, struct app *app, size_t scroll, int footer);
/* One row of the first `length` bytes of text. */
void pen_line(struct pen *p, int indent, struct kt_style tone, const char *text, size_t length);
/* A label column and a value wrapped with a hanging indent under itself;
 * an empty label wraps plain text at x. */
struct hanging { int x, width; const char *label; struct kt_style label_tone; };
void pen_hanging(struct pen *p, const struct hanging *h, const char *value, struct kt_style tone);
void pen_text(struct pen *p, int indent, struct kt_style tone, const char *text);
/* A muted label and its value; an empty value shows as "-". */
void pen_pair(struct pen *p, const char *label, const char *value, struct kt_style tone);
/* How far the body scrolls: its last row at the bottom of the area. */
size_t pen_scroll_limit(const struct pen *p);
#endif
