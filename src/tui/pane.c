#include "pane.h"

const char *glyph(const struct app *app, const char *utf8, const char *ascii) { return app->ascii ? ascii : utf8; }

void pane_heading(struct app *app, const struct pane *p, int indent, int y, const char *name, size_t count) {
    char text[24];
    int x = p->x + indent, width = p->width - indent, taken = kt_text_width(name) + 1;
    snprintf(text, sizeof(text), "%zu", count);
    kt_text(&app->frame, (struct kt_rect){x, y, width, 1}, name, KT_STYLE(KT_COLOR_MUTED, KT_COLOR_SURFACE, KT_BOLD));
    kt_text(&app->frame, (struct kt_rect){x + taken, y, width - taken, 1}, text, KT_FAINT);
}

void pane_strip(struct app *app, const struct pane *p, const char *const names[], size_t count, size_t active) {
    size_t i;
    int x = p->x;
    pane_rule_styled(&app->frame, (struct kt_rect){p->x, p->y, p->width + 1, 1}, NULL, p->focused);
    for (i = 0; i < count; i++) {
        int width = kt_text_width(names[i]);
        struct kt_style tone = i != active ? KT_MUTED : p->focused ? KT_FOCUS : KT_STRONG;
        if (x + width + 2 > p->x + p->width) break;
        kt_fill(&app->frame, (struct kt_rect){x, p->y, width + 2, 1}, KT_BASE);
        kt_text(&app->frame, (struct kt_rect){x, p->y, width, 1}, names[i], tone);
        x += width + 2;
    }
}

void pane_note(struct app *app, const struct pane *p, const char *note) {
    int width = kt_text_width(note);
    if (!note[0] || width + 16 > p->width) return;
    kt_fill(&app->frame, (struct kt_rect){p->x + p->width - width - 4, p->y, width + 2, 1}, KT_BASE);
    kt_text(&app->frame, (struct kt_rect){p->x + p->width - width - 3, p->y, width, 1}, note, KT_MUTED);
}

void pane_content(struct app *app, const struct pane *p) {
    app->content_x = p->x; app->content_width = p->width;
    app->line = p->body; app->limit = p->bottom;
}

void pane_sink(struct app *app, const struct pane *p) {
    kt_ground(&app->frame, (struct kt_rect){0, p->y, p->x + p->width + 1, p->bottom - p->y}, KT_COLOR_SURFACE, KT_COLOR_SUNKEN);
}
