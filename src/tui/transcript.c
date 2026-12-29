#define _POSIX_C_SOURCE 200809L
#include "transcript_model.h"
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
/* See transcript.h. The model is two rows of 512 columns without history:
 * a line longer than one row wraps into the second row, which is moved into
 * the logical line buffer, so only TRANSCRIPT_COLUMNS bounds a line. */

struct transcript *transcript_new(void) {
    struct transcript *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    if (!kt_term_init(&t->model, t->primary, t->alternate, TRANSCRIPT_MODEL_COLUMNS, 2, NULL, 0,
                      TRANSCRIPT_MODEL_COLUMNS, 2)) { free(t); return NULL; }
    return t;
}

void transcript_free(struct transcript *t) {
    if (!t) return;
    free(t->document.text); free(t->document.lines); free(t->document.cells);
    free(t);
}

void transcript_reset(struct transcript *t) {
    kt_term_reset(&t->model);
    t->diff = false; t->diff_indent = 0; t->count = 0; t->truncated = false;
}

static struct kt_screen *active(struct transcript *t) {
    return t->model.alternate_active ? &t->model.alternate : &t->model.primary;
}

static void blank_rows(struct kt_screen *s, int first, int count) {
    struct kt_canvas rows;
    if (kt_canvas_view(&rows, &s->canvas, (struct kt_rect){0, first, s->canvas.width, count})) kt_clear(&rows, KT_BASE);
}

/* Moves a filled first row into the logical line and scrolls the second up. */
static void flush_row(struct transcript *t, struct kt_screen *s, size_t *offset) {
    size_t take = TRANSCRIPT_MODEL_COLUMNS;
    if (*offset + take > TRANSCRIPT_COLUMNS) { take = TRANSCRIPT_COLUMNS - *offset; t->truncated = true; }
    memcpy(t->line + *offset, s->canvas.cells, take * sizeof(*t->line));
    *offset += take;
    memmove(s->canvas.cells, s->canvas.cells + s->canvas.stride, TRANSCRIPT_MODEL_COLUMNS * sizeof(*t->line));
    blank_rows(s, 1, 1);
    s->y = 0;
}

/* Trailing spaces are padding even with a background (a provider's shaded
 * input box): wrapping them would add rows of blank color. */
static bool content(const struct kt_cell *cell) {
    return cell->glyph != ' ' || cell->width != 1 || cell->combining_count ||
        (cell->attributes & (KT_REVERSE | KT_UNDERLINE));
}

/* Bytes in an escape string (OSC, DCS, APC, PM, SOS) through its terminator. */
static size_t string_length(const char *text, size_t length) {
    size_t i;
    for (i = 2; i < length; i++) {
        if (text[i] == 7) return i + 1;
        if (text[i] == 27 && i + 1 < length && text[i + 1] == '\\') return i + 2;
    }
    return length;
}

/* Length of the escape sequence at text (text[0] is ESC). A transcript keeps
 * rendition (SGR), in-line editing (EL, CHA, CUF, CUB) and character-set
 * designation; screen erasure, vertical movement, resets and strings would
 * damage or leak captured text, so they are dropped. */
static size_t escape_length(const char *text, size_t length, bool *keep) {
    size_t i = 2;
    *keep = false;
    if (length < 2) return length;
    if (!text[1]) return 2;
    if (strchr("]P_^X", text[1])) return string_length(text, length);
    if (strchr("()*+", text[1])) { *keep = length >= 3; return length >= 3 ? 3 : length; }
    if (text[1] != '[') return 2;
    while (i < length && (unsigned char)text[i] >= 0x20 && (unsigned char)text[i] <= 0x3f) i++;
    if (i >= length) return length;
    *keep = text[i] && strchr("mKGCD", text[i]) != NULL;
    return i + 1;
}

/* Feeds one line through the model; returns columns already moved into the
 * logical line by wrapping. */
static size_t feed_line(struct transcript *t, const char *text, size_t length) {
    size_t i, offset = 0;
    for (i = 0; i < length; i++) {
        struct kt_screen *s;
        if (text[i] == 27) {
            bool keep;
            size_t n = escape_length(text + i, length - i, &keep);
            if (keep) kt_term_feed(&t->model, text + i, n);
            i += n - 1;
            continue;
        }
        if (text[i] == '\v' || text[i] == '\f') continue;
        kt_term_feed(&t->model, text + i, 1);
        s = active(t);
        if (!s->y) continue;
        if (offset >= TRANSCRIPT_COLUMNS) { t->truncated = true; break; }
        flush_row(t, s, &offset);
    }
    return offset;
}

size_t transcript_parse(struct transcript *t, const char *text, size_t length) {
    struct kt_screen *s;
    size_t offset, used;
    blank_rows(&t->model.primary, 0, 2); blank_rows(&t->model.alternate, 0, 2);
    t->model.primary.x = t->model.primary.y = t->model.alternate.x = t->model.alternate.y = 0;
    t->model.primary.wrap_pending = t->model.alternate.wrap_pending = false;
    t->truncated = false;
    offset = feed_line(t, text, length);
    kt_term_finish(&t->model);
    s = active(t);
    used = TRANSCRIPT_MODEL_COLUMNS;
    if (offset + used > TRANSCRIPT_COLUMNS) { used = TRANSCRIPT_COLUMNS - offset; t->truncated = true; }
    memcpy(t->line + offset, s->canvas.cells, used * sizeof(*t->line));
    for (t->count = offset + used; t->count && !content(&t->line[t->count - 1]); t->count--) {}
    return t->count;
}

/* The cells of one interpreted line: the last parsed one or a kept one. */
struct cells { const struct kt_cell *at; size_t count; bool truncated; };

static struct cells parsed(const struct transcript *t) { return (struct cells){t->line, t->count, t->truncated}; }

/* End of the row that starts at start: at most room cells, never splitting a
 * wide cell from its continuation. */
static size_t segment_end(const struct cells *l, size_t start, size_t room) {
    size_t end = start + room < l->count ? start + room : l->count;
    if (end < l->count && end > start + 1 && !l->at[end].width) end--;
    return end;
}

static size_t row_room(int width, bool continuation) {
    size_t room = width > 2 ? (size_t)width : 2;
    return continuation ? room - 1 : room;
}

static size_t cells_rows(const struct cells *l, int width) {
    size_t rows = 1, start = segment_end(l, 0, row_room(width, false));
    while (start < l->count) { rows++; start = segment_end(l, start, row_room(width, true)); }
    return rows;
}

size_t transcript_rows(const struct transcript *t, int width) {
    struct cells line = parsed(t);
    return cells_rows(&line, width);
}

/* Captured rendition is kept (colors only when enabled); unstyled cells take
 * the line tone so diffs and headings follow the theme. */
static struct kt_cell styled_cell(const struct kt_cell *source, struct kt_style tone, bool color, bool unicode) {
    struct kt_cell cell = *source;
    if (!color) cell.foreground = cell.background = KT_DEFAULT;
    if (!cell.attributes && cell.foreground == KT_DEFAULT && cell.background == KT_DEFAULT) {
        cell.foreground = tone.fg; cell.background = tone.bg; cell.attributes = tone.attrs;
    }
    if (!unicode && (cell.glyph > 126 || !cell.width || cell.combining_count)) {
        cell.glyph = cell.width ? kt_ascii_fallback(cell.glyph) : ' ';
        cell.width = 1; cell.combining_count = 0;
    }
    return cell;
}

static void draw_segment(const struct cells *l, struct kt_canvas *c, int x, int y, size_t start, size_t end,
                         struct kt_style tone, bool color) {
    size_t i;
    for (i = start; i < end && x + (int)(i - start) < c->width; i++)
        c->cells[(size_t)y * (size_t)c->stride + (size_t)x + (i - start)] = styled_cell(&l->at[i], tone, color, c->unicode);
}

/* One wrapped row: continuation marker, cells, and a truncation marker on
 * the last row of a line longer than TRANSCRIPT_COLUMNS. */
static void draw_row(const struct cells *l, struct kt_canvas *c, struct kt_rect row, size_t start, size_t end,
                     bool continuation, struct kt_style tone, bool color) {
    struct kt_canvas line;
    if (kt_canvas_view(&line, c, row)) kt_clear(&line, KT_BASE);
    if (continuation) kt_put(c, row.x, row.y, c->unicode ? 0x21aaU : '>', KT_MUTED);
    draw_segment(l, c, row.x + (continuation ? 1 : 0), row.y, start, end, tone, color);
    if (end >= l->count && l->truncated) kt_put(c, row.x + row.width - 1, row.y, c->unicode ? 0x2026U : '~', KT_MUTED);
}

static int cells_draw(const struct cells *l, struct kt_canvas *c, struct kt_rect area,
                      size_t first, struct kt_style tone, bool color) {
    size_t row = 0, start = 0;
    int y = area.y, bottom = area.y + area.height < c->height ? area.y + area.height : c->height;
    if (area.width < 2 || area.x < 0 || area.x + area.width > c->width) return 0;
    do {
        size_t end = segment_end(l, start, row_room(area.width, row > 0));
        if (row >= first && y < bottom) draw_row(l, c, (struct kt_rect){area.x, y++, area.width, 1}, start, end, row > 0, tone, color);
        start = end; row++;
    } while (start < l->count);
    return y - area.y;
}

int transcript_draw(const struct transcript *t, struct kt_canvas *c, struct kt_rect area,
                    size_t first, struct kt_style tone, bool color) {
    struct cells line = parsed(t);
    return cells_draw(&line, c, area, first, tone, color);
}

/* ASCII text of the line from column first, for prefix classification. */
static size_t line_text(const struct transcript *t, size_t first, char *out, size_t size) {
    size_t used = 0, i;
    for (i = first; i < t->count && used + 1 < size; i++) {
        if (!t->line[i].width) continue;
        out[used++] = t->line[i].glyph < 128 ? (char)t->line[i].glyph : '?';
    }
    out[used] = '\0';
    return used;
}

static size_t indent(const struct transcript *t) {
    size_t i = 0;
    while (i < t->count && t->line[i].glyph == ' ') i++;
    return i;
}

static bool starts(const char *text, const char *prefix) { return !strncmp(text, prefix, strlen(prefix)); }

static bool diff_header(const char *text) {
    return starts(text, "diff --git ") || starts(text, "--- a/") || starts(text, "+++ b/") ||
        starts(text, "--- /dev/null") || starts(text, "+++ /dev/null");
}

/* Enters diff context on a header, hunk or ```diff fence; returns its tone. */
static bool diff_entry(struct transcript *t, const char *text, size_t at, struct kt_style *tone) {
    if (starts(text, "```diff")) { t->diff = true; t->diff_indent = at; *tone = KT_MUTED; return true; }
    if (t->diff && starts(text, "```")) { t->diff = false; *tone = KT_MUTED; return true; }
    if (diff_header(text) || (t->diff && (starts(text, "index ") || starts(text, "new file mode") ||
        starts(text, "deleted file mode")))) { t->diff = true; t->diff_indent = at; *tone = KT_STRONG; return true; }
    if (starts(text, "@@ ") && strstr(text + 3, "@@")) { t->diff = true; t->diff_indent = at; *tone = KT_FOCUS; return true; }
    return false;
}

/* Theme tone of a unified-diff line in context; leaves context otherwise. */
static struct kt_style diff_tone(struct transcript *t, struct kt_style tone) {
    char text[64];
    size_t at = indent(t);
    struct kt_style entry;
    line_text(t, at, text, sizeof(text));
    if (diff_entry(t, text, at, &entry)) return entry;
    if (!t->diff || !t->count) return tone;
    if (at < t->diff_indent && at < t->count) { t->diff = false; return tone; }
    line_text(t, t->diff_indent, text, sizeof(text));
    if (text[0] == '+') return KT_SUCCESS;
    if (text[0] == '-') return KT_DANGER;
    if (text[0] != ' ' && text[0] != '\\') t->diff = false;
    return tone;
}

static char lower(char c) { return (char)tolower((unsigned char)c); }

static void lower_text(char *text) {
    for (; *text; text++) *text = lower(*text);
}

/* Provider key hints ("esc to interrupt", "? for shortcuts", "ctrl+o")
 * describe live input, not this read-only view. */
static bool hint_line(const struct transcript *t) {
    static const char *hints[] = {"esc to ", "? for shortcuts", "ctrl+", "ctrl-", "shift+tab", "for agents",
                                  "enter to ", "tab to ", "to interrupt", "to cycle"};
    char text[TRANSCRIPT_MODEL_COLUMNS];
    size_t i;
    line_text(t, 0, text, sizeof(text));
    lower_text(text);
    for (i = 0; i < sizeof(hints) / sizeof(*hints); i++) if (strstr(text, hints[i])) return true;
    return false;
}

static size_t line_length(const char *text, size_t length) {
    const char *end = memchr(text, '\n', length);
    return end ? (size_t)(end - text) : length;
}

/* ---- the kept document ---------------------------------------------------- */

/* Makes room for needed elements of size bytes in a buffer that grows by half. */
static bool reserve(void **buffer, size_t *room, size_t needed, size_t size) {
    size_t next = needed + needed / 2U;
    void *grown;
    if (needed <= *room) return true;
    if (next < needed || next > SIZE_MAX / size || !(grown = realloc(*buffer, next * size))) return false;
    *buffer = grown; *room = next;
    return true;
}

/* Keeps the last parsed line and its tone. */
static bool keep_line(struct transcript *t) {
    struct transcript_document *d = &t->document;
    void *lines = d->lines, *cells = d->cells;
    bool room = reserve(&lines, &d->line_room, d->line_count + 1U, sizeof(*d->lines));
    d->lines = lines;
    room = room && reserve(&cells, &d->cell_room, d->cell_count + t->count, sizeof(*d->cells));
    d->cells = cells;
    if (!room) return false;
    d->lines[d->line_count++] = (struct transcript_line){.first = d->cell_count, .count = t->count, .tone = diff_tone(t, KT_BASE), .truncated = t->truncated};
    if (t->count) memcpy(d->cells + d->cell_count, t->line, t->count * sizeof(*d->cells));
    d->cell_count += t->count;
    if (!d->hints && hint_line(t)) d->hints = true;
    return true;
}

static bool keep_text(struct transcript_document *d, const char *text, size_t length) {
    void *bytes = d->text;
    bool room = reserve(&bytes, &d->text_room, length + 1U, 1U);
    d->text = bytes;
    if (!room) return false;
    if (length) memcpy(d->text, text, length);
    d->length = length;
    return true;
}

/* Interprets the document unless it is the one kept: every line up to the
 * last with visible content, or one empty line when there is none. */
static bool document_read(struct transcript *t, const char *text, size_t length) {
    struct transcript_document *d = &t->document;
    size_t at = 0, visible = 0;
    if (d->valid && d->length == length && !memcmp(d->text, text, length)) return true;
    d->valid = d->hints = false; d->line_count = d->cell_count = 0; d->width = 0;
    if (!keep_text(d, text, length)) return false;
    transcript_reset(t);
    while (at < length) {
        size_t n = line_length(text + at, length - at);
        bool shown = transcript_parse(t, text + at, n) != 0;
        if (!keep_line(t)) return false;
        if (shown) visible = d->line_count;
        at += n + 1;
    }
    d->line_count = visible;
    if (!visible) {
        transcript_reset(t);
        if (!keep_line(t)) return false;
    }
    d->valid = true;
    return true;
}

static struct cells kept(const struct transcript_document *d, size_t line) {
    const struct transcript_line *l = &d->lines[line];
    return (struct cells){d->cells ? d->cells + l->first : NULL, l->count, l->truncated};
}

/* Counts the wrapped rows before each line, once for a width: scrolling
 * then finds its first line without wrapping all those above it. */
static void document_wrap(struct transcript_document *d, int width) {
    size_t line;
    if (d->width == width) return;
    d->rows = 0; d->width = width;
    for (line = 0; line < d->line_count; line++) {
        struct cells l = kept(d, line);
        d->lines[line].row = d->rows;
        d->rows += cells_rows(&l, width);
    }
}

/* The line that the wrapped row belongs to. */
static size_t line_of_row(const struct transcript_document *d, size_t row) {
    size_t low = 0, high = d->line_count;
    while (high - low > 1) {
        size_t middle = low + (high - low) / 2;
        if (d->lines[middle].row <= row) low = middle; else high = middle;
    }
    return low;
}

/* Draws the document's rows from first on; returns how many. */
static size_t document_draw(const struct transcript_document *d, struct kt_canvas *c, struct kt_rect area, size_t first, bool color) {
    size_t line;
    int y = area.y, bottom = area.y + area.height;
    for (line = line_of_row(d, first); line < d->line_count && y < bottom; line++) {
        const struct transcript_line *at = &d->lines[line];
        struct cells l = kept(d, line);
        y += cells_draw(&l, c, (struct kt_rect){area.x, y, area.width, bottom - y}, first > at->row ? first - at->row : 0, at->tone, color);
    }
    return (size_t)(y - area.y);
}

void transcript_render(struct transcript *t, struct kt_canvas *c, struct kt_rect area,
                       const char *text, size_t length, struct transcript_layout *layout) {
    size_t room = area.height > 0 ? (size_t)area.height : 0, last;
    layout->hints = false; layout->drawn = layout->rows = 0;
    if (!room || area.width < 2 || !document_read(t, text, length)) return;
    layout->hints = t->document.hints;
    document_wrap(&t->document, area.width);
    layout->rows = t->document.rows;
    last = layout->rows > room ? layout->rows - room : 0;
    if (layout->back > last) layout->back = last;
    if (layout->follow) layout->scroll = last - layout->back;
    else if (layout->scroll > last) layout->scroll = last;
    layout->drawn = document_draw(&t->document, c, area, layout->scroll, layout->color);
}
