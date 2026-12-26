#include "pen.h"

void pen_begin(struct pen *p, struct app *app, size_t scroll, int footer) {
    p->app = app; p->row = 0; p->skip = scroll; p->more = false;
    p->top = app->line; p->bottom = app->limit - footer;
}

void pen_line(struct pen *p, int indent, struct kt_style tone, const char *text, size_t length) {
    char line[1024];
    struct app *app = p->app;
    if (p->row++ < p->skip) return;
    if (app->line >= p->bottom) { p->more = true; return; }
    snprintf(line, sizeof(line), "%.*s", (int)(length < sizeof(line) ? length : sizeof(line) - 1), text);
    column(app, indent, app->content_width - indent, tone, line);
    app->line++;
}

void pen_hanging(struct pen *p, const struct hanging *h, const char *value, struct kt_style tone) {
    int width = p->app->content_width - h->x - h->width;
    const char *rest = value;
    if (width < 8) width = 8;
    do {
        size_t take = wrap_length(rest, width);
        if (p->row >= p->skip && p->app->line < p->bottom && rest == value && h->label[0])
            column(p->app, h->x, h->width, h->label_tone, h->label);
        pen_line(p, h->x + h->width, tone, rest, take);
        /* wrap_length never exceeds strlen(rest), so rest stays within the
         * string and at worst reaches its terminator. */
        rest += take;
        while (*rest == ' ') rest++; // NOLINT(clang-analyzer-security.ArrayBound)
    } while (*rest);
}

void pen_text(struct pen *p, int indent, struct kt_style tone, const char *text) {
    struct hanging h = {indent, 0, "", KT_BASE};
    pen_hanging(p, &h, text, tone);
}

void pen_pair(struct pen *p, const char *label, const char *value, struct kt_style tone) {
    struct hanging h = {2, p->app->content_width < 70 ? 14 : 20, label, KT_MUTED};
    pen_hanging(p, &h, value[0] ? value : "-", tone);
}

size_t pen_scroll_limit(const struct pen *p) {
    size_t visible = p->bottom > p->top ? (size_t)(p->bottom - p->top) : 1U;
    return p->row > visible ? p->row - visible : 0U;
}
