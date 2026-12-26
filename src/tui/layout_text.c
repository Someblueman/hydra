#include "internal.h"
/* Shared text layout for the detail-style views: labelled rows that wrap
 * under their value, names that end in an ellipsis instead of a cut word,
 * paths that keep their head and tail, and the lead block every screen
 * opens with (what it is, its state, and what the user can do). */

/* One row of formatted text at x, y, clipped to width. */
void canvas_text(struct kt_canvas *c, int x, int y, int width, struct kt_style tone, const char *format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format); vsnprintf(buffer, sizeof(buffer), format, args); va_end(args);
    kt_text(c, (struct kt_rect){x, y, width, 1}, buffer, tone);
}

static const char *ellipsis(const struct app *app) { return app->ascii ? "..." : "\xe2\x80\xa6"; }
static size_t ellipsis_columns(const struct app *app) { return app->ascii ? 3U : 1U; }

static size_t text_prefix(const char *text, size_t width) { return kt_text_fit(text, strlen(text), (int)width, NULL); }

size_t character_length(const char *text, size_t length) {
    size_t n = length ? 1U : 0U;
    while (n && n < length && ((unsigned char)text[n] & 0xC0U) == 0x80U) n++;
    return n;
}

size_t wrap_fit(const char *text, size_t length, size_t width) {
    size_t fits = kt_text_fit(text, length, (int)width, NULL);
    return fits ? fits : character_length(text, length);
}

size_t wrap_length(const char *text, int width) {
    size_t length = strlen(text), fits = wrap_fit(text, length, width > 0 ? (size_t)width : 0U), cut = fits;
    if (fits >= length) return length;
    while (cut > 0 && text[cut - 1] != ' ') cut--;
    return cut > 1 ? cut - 1 : fits;
}

/* text within width columns: whole, or its start and an ellipsis. */
void fit_text(const struct app *app, const char *text, size_t width, char *out, size_t size) {
    size_t length = (size_t)kt_text_width(text), keep, dots = ellipsis_columns(app);
    if (length <= width) { snprintf(out, size, "%s", text); return; }
    if (width <= dots) { keep = text_prefix(text, width); snprintf(out, size, "%.*s", (int)keep, text); return; }
    keep = text_prefix(text, width - dots);
    snprintf(out, size, "%.*s%s", (int)keep, text, ellipsis(app));
}

/* A path or URL within width columns: its first segment and the end of the
 * path stay readable, the middle is elided. */
void fit_path(const struct app *app, const char *path, size_t width, char *out, size_t size) {
    size_t length = (size_t)kt_text_width(path), head, tail_from, dots = ellipsis_columns(app);
    if (length <= width) { snprintf(out, size, "%s", path); return; }
    if (width < 8U + dots) { fit_text(app, path, width, out, size); return; }
    head = text_prefix(path, width / 3U);
    tail_from = text_prefix(path, length - (width - width / 3U - dots));
    /* A wide character on the cut goes whole, so the tail fits. */
    while ((size_t)kt_text_width(path + tail_from) > width - width / 3U - dots)
        tail_from += character_length(path + tail_from, strlen(path + tail_from));
    snprintf(out, size, "%.*s%s%s", (int)head, path, ellipsis(app), path + tail_from);
}

size_t wrap_chunk(const char *text, size_t length, size_t width) {
    size_t fits = wrap_fit(text, length, width), cut;
    if (fits >= length) return length;
    for (cut = fits; cut > fits / 2U; cut--) if (text[cut] == ' ') return cut;
    return fits;
}

/* "Label       text" with the text wrapped under itself; the label column
 * is label_width wide. The first *skip rows are counted off instead of
 * drawn (a scrolled detail); rows beyond the content area are not drawn. */
void labelled_skip(struct app *app, int label_width, const char *label, const char *text, struct kt_style tone, size_t *skip) {
    size_t length = strlen(text), offset = 0U, width;
    int saved_x = app->content_x, saved_width = app->content_width;
    bool first = true;
    app->content_x += label_width; app->content_width -= label_width;
    width = app->content_width > 0 ? (size_t)app->content_width : 1U;
    do {
        char piece[1024];
        size_t start = offset, chunk = wrap_chunk(text + offset, length - offset, width);
        offset += chunk;
        offset += strspn(text + offset, " ");
        if (*skip) { (*skip)--; first = false; continue; }
        if (app->line >= app->limit) break;
        snprintf(piece, sizeof(piece), "%.*s", (int)(chunk < sizeof(piece) ? chunk : sizeof(piece) - 1U), text + start);
        if (first) column(app, -label_width, label_width, KT_MUTED, label);
        column(app, 0, app->content_width, tone, piece);
        app->line++;
        first = false;
    } while (offset < length);
    app->content_x = saved_x; app->content_width = saved_width;
}

void labelled_at(struct app *app, int label_width, const char *label, const char *text, struct kt_style tone) {
    size_t skip = 0U;
    if (app->line >= app->limit) return;
    labelled_skip(app, label_width, label, text, tone, &skip);
}

/* Wrapped prose after skipping *skip rows, as labelled_skip does. */
void paragraph_skip(struct app *app, const char *text, struct kt_style tone, size_t *skip) {
    size_t length = strlen(text), offset = 0U, width = app->content_width > 0 ? (size_t)app->content_width : 1U;
    while (offset < length) {
        size_t chunk = wrap_chunk(text + offset, length - offset, width);
        if (*skip) (*skip)--;
        else if (app->line < app->limit) {
            char line[2048];
            text_set(line, sizeof(line), "%.*s", (int)chunk, text + offset);
            column(app, 0, app->content_width, tone, line);
            app->line++;
        }
        offset += chunk;
        offset += strspn(text + offset, " ");
    }
}

void paragraph(struct app *app, const char *text, struct kt_style tone) {
    size_t skip = 0U;
    paragraph_skip(app, text, tone, &skip);
}

void labelled(struct app *app, const char *label, const char *text, struct kt_style tone) {
    labelled_at(app, DETAIL_LABEL, label, text, tone);
}

/* Two labelled values per row where the view is wide enough to keep both
 * readable; one per row otherwise, so neither is cut. */
void labelled_pair(struct app *app, const char *left_label, const char *left, struct kt_style left_tone,
                   const char *right_label, const char *right, struct kt_style right_tone) {
    if (app->content_width >= 110 && (int)strlen(left) < app->content_width / 2 - 13 &&
        (int)strlen(right) < app->content_width / 2 - 12) {
        pair(app, left_label, left, left_tone, right_label, right, right_tone); return;
    }
    labelled(app, left_label, left, left_tone);
    labelled(app, right_label, right, right_tone);
}

/* A muted eyebrow above a strong title that wraps between words: the first
 * rows of a detail screen say what is being looked at. */
void lead_block(struct app *app, const char *eyebrow, const char *title) {
    if (eyebrow && eyebrow[0]) { style(app, TONE_MUTED); linef(app, "%s", eyebrow); style(app, TONE_BASE); }
    paragraph(app, title, KT_STRONG);
}
