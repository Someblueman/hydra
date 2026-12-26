#ifndef KT_EFFECTS_H
#define KT_EFFECTS_H
/* Depth and structure over what is drawn: gradients, shadows, connecting
 * lines and node cards. Portable and allocation-free, like the core. */
#include "kettle.h"

/* Recolours the text in `area` from one token's colour at the left edge to
 * another's at the right, for a bar or a heading. Where the colours are the
 * terminal's own, each half takes the nearer one. */
void kt_gradient(struct kt_canvas *canvas, struct kt_rect area, enum kt_token from, enum kt_token to);
/* The shadow of something standing at `area`: one row below it and two
 * columns right of it, darkened. Draw it before the thing itself. */
void kt_shadow(struct kt_canvas *canvas, struct kt_rect area);

/* A line through `count` points, each on the same row or column as the one
 * before it (a path that is not stops there), turning with a corner. Where it
 * meets a line already drawn the glyphs join into the tee or crossing that
 * shows both, so the edges of a graph can be drawn one at a time. It never
 * draws over text. */
struct kt_point { int x, y; };
void kt_path(struct kt_canvas *canvas, const struct kt_point *points, size_t count, struct kt_style style);

/* A node of a graph: a small raised panel, KT_CARD_HEIGHT rows, with an edge
 * in its state's tone, a glyph and title, and a quieter second line. */
#define KT_CARD_HEIGHT 2
struct kt_card {
    const char *glyph, *title, *detail;   /* glyph and detail may be NULL     */
    const char *note;                     /* right end of the first row, or NULL */
    kt_color tone;                        /* of the edge and the glyph        */
    bool selected;
    bool active;                          /* draws the eye along the edge     */
    double phase;                         /* 0-1, kt_motion_phase             */
};
void kt_card_view(const struct kt_card *card, struct kt_canvas *canvas, struct kt_rect area);

#endif
