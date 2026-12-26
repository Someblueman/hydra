#include "markdown.h"
#include <string.h>

/* Block by block: each finds the range of the text it covers, then lays it
 * out word by word. A row is counted whether it is drawn or not, so the same
 * pass measures, draws and scrolls. */

struct page {
    struct kt_canvas *canvas;    /* NULL: only count                          */
    struct kt_rect area;
    int first, row;              /* the first row shown; the row being laid out */
};
struct range { const char *at, *end; };

/* The canvas row of a laid out row, or -1 outside the area. */
static int screen_row(const struct page *p, int row) {
    int y = row - p->first;
    return p->canvas && y >= 0 && y < p->area.height ? p->area.y + y : -1;
}

/* ---- lines --------------------------------------------------------------- */

static struct range line_at(const char *at) {
    const char *end = strchr(at, '\n');
    return (struct range){at, end ? end : at + strlen(at)};
}
static const char *after(struct range line) { return *line.end ? line.end + 1 : line.end; }
static size_t indent_of(struct range line) {
    size_t n = 0;
    while (line.at + n < line.end && line.at[n] == ' ') n++;
    return n;
}

static bool blank_line(struct range line) {
    for (; line.at < line.end; line.at++) if (*line.at != ' ' && *line.at != '\t' && *line.at != '\r') return false;
    return true;
}

static bool fence(struct range line) {
    line.at += indent_of(line);
    return line.end - line.at >= 3 && !strncmp(line.at, "```", 3);
}

static int heading_level(struct range line) {
    int level = 0;
    while (line.at + level < line.end && line.at[level] == '#') level++;
    return level && level <= 6 && line.at + level < line.end && line.at[level] == ' ' ? level : 0;
}

/* Three or more of one of - * _ and nothing else. */
static bool rule(struct range line) {
    size_t n = 0;
    line.at += indent_of(line);
    while (line.at + n < line.end && line.at[n] == *line.at) n++;
    return n >= 3 && strchr("-*_", *line.at) && line.at + n == line.end;
}

/* The bytes of a list marker and the blank after it ("- ", "12. "), or 0. */
static size_t marker(struct range line) {
    size_t n = 0;
    line.at += indent_of(line);
    if (line.end - line.at >= 2 && strchr("-*+", *line.at) && line.at[1] == ' ') return 2;
    while (n < 4 && line.at + n < line.end && line.at[n] >= '0' && line.at[n] <= '9') n++;
    return n && line.end - line.at >= (ptrdiff_t)n + 2 && strchr(".)", line.at[n]) && line.at[n + 1] == ' ' ? n + 2 : 0;
}

static bool quoted(struct range line) { return line.at < line.end && *line.at == '>'; }
static bool table(struct range line) { return line.at < line.end && *line.at == '|'; }

static bool starts_block(struct range line) {
    return blank_line(line) || fence(line) || heading_level(line) || rule(line) || marker(line) || quoted(line) || table(line);
}

/* A line and the plain lines that carry it on. */
static struct range paragraph(struct range line) {
    while (*line.end) {
        struct range next = line_at(line.end + 1);
        if (starts_block(next)) break;
        line.end = next.end;
    }
    return line;
}

/* ---- words --------------------------------------------------------------- */

/* What the open markers say about the text now. */
struct inline_state { struct kt_style base; bool bold, italic, code; };

static struct kt_style look(const struct inline_state *s) {
    struct kt_style style = s->base;
    if (s->code) style.fg = KT_COLOR_ACCENT;
    if (s->bold) style.attrs |= KT_BOLD;
    if (s->italic) style.attrs |= KT_ITALIC;
    return style;
}

static bool gap(char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }

/* Is there another `mark` of `n` bytes that closes one opened before `from`? */
static bool closes(const char *from, const char *end, const char *mark, size_t n) {
    for (; from + n <= end; from++) if (!strncmp(from, mark, n) && (*mark == '`' || !gap(from[-1]))) return true;
    return false;
}

/* The state a marker of `n` bytes flips, or NULL when it is only text: an
 * opening one must have text after it and its partner later on. */
static bool *flipped(struct inline_state *s, struct range r, const char *start, size_t n) {
    bool *state = *r.at == '`' ? &s->code : n == 2 ? &s->bold : &s->italic;
    if (*state) return state;
    if (r.at + n >= r.end || gap(r.at[n])) return NULL;
    /* snake_case is a name */
    if (*r.at == '_' && r.at > start && !gap(r.at[-1]) && !strchr("(\"'*", r.at[-1])) return NULL;
    return closes(r.at + n + 1, r.end, r.at, n) ? state : NULL;
}

/* Consumes a marker at r.at, returning its bytes, or 0 when text is there. */
static size_t take_marker(struct inline_state *s, struct range r, const char *start) {
    size_t n = 1;
    bool *state;
    if (!strchr("*_`", *r.at) || (s->code && *r.at != '`')) return 0;
    if (*r.at != '`' && r.at + 1 < r.end && r.at[1] == *r.at) n = 2;
    if (!(state = flipped(s, r, start, n))) return 0;
    *state = !*state;
    return n;
}

/* One scalar or marker of a word: advances r->at, returns the columns taken
 * and, when a row is given, draws it. */
static int step(const struct page *p, struct inline_state *s, struct range *r, const char *start, int x, int y) {
    uint32_t cp;
    size_t n = take_marker(s, *r, start);
    int width;
    if (n) { r->at += n; return 0; }
    if (*r->at == '\\' && !s->code && r->at + 1 < r->end && strchr("\\`*_#-+.![](){}<>|", r->at[1])) r->at++;
    n = kt_utf8_decode(r->at, (size_t)(r->end - r->at), &cp);
    r->at += n ? n : 1;
    if (y >= 0) width = kt_put_scalar(p->canvas, (struct kt_rect){p->area.x, y, p->area.width, 1}, p->area.x + x, cp, look(s));
    else width = kt_codepoint_width(cp);
    return width < 0 ? y >= 0 ? 0 : 1 : width;
}

/* The columns of the word at r, without changing anything. */
static int word_width(const struct page *p, struct inline_state s, struct range r, const char *start) {
    int width = 0;
    while (r.at < r.end && !gap(*r.at)) width += step(p, &s, &r, start, 0, -1);
    return width;
}

/* Draws the word at r from column x and returns the column after it. One
 * longer than a row goes on in the next. */
static int draw_word(struct page *p, struct inline_state *s, struct range *r, const char *start, int x, int indent) {
    while (r->at < r->end && !gap(*r->at)) {
        struct inline_state ahead = *s;
        struct range next = *r;
        int width = step(p, &ahead, &next, start, x, -1);
        if (x + width > p->area.width && x > indent) { p->row++; x = indent; }
        (void)step(p, s, r, start, x, screen_row(p, p->row));
        x += width;
    }
    return x;
}

/* Lays out a range from column `x` of the current row, later rows from
 * `indent`; ends on the row after it. */
static void flow(struct page *p, struct range r, int x, int indent, struct kt_style base) {
    struct inline_state s = {base, false, false, false};
    const char *start = r.at;
    bool fresh = true;           /* nothing on this row yet */
    if (indent > p->area.width / 2) indent = p->area.width / 2;
    while (r.at < r.end) {
        if (gap(*r.at)) { r.at++; continue; }
        if (!fresh && x + 1 + word_width(p, s, r, start) > p->area.width) { p->row++; x = indent; fresh = true; }
        if (!fresh) {
            int y = screen_row(p, p->row);
            if (y >= 0) kt_put(p->canvas, p->area.x + x, y, ' ', look(&s));
            x++;
        }
        x = draw_word(p, &s, &r, start, x, indent);
        fresh = false;
    }
    p->row++;
}

/* ---- blocks -------------------------------------------------------------- */

static void draw_text(const struct page *p, int x, const char *text, struct kt_style style) {
    int y = screen_row(p, p->row);
    if (y >= 0) kt_text(p->canvas, (struct kt_rect){p->area.x + x, y, p->area.width - x, 1}, text, style);
}

static const char *draw_heading(struct page *p, struct range line, int level) {
    struct range text = {line.at + level + 1, line.end};
    flow(p, text, 0, 0, KT_INK(level <= 2 ? KT_COLOR_ACCENT : KT_COLOR_TEXT, KT_BOLD));
    return after(line);
}

static const char *draw_item(struct page *p, struct range line) {
    size_t n = marker(line), indent = indent_of(line);
    int x = indent < 16 ? (int)indent : 16;
    char number[8] = "";
    struct range all = paragraph(line);
    memcpy(number, line.at + indent, n - 1);
    draw_text(p, x, n == 2 ? "\xe2\x80\xa2" : number, KT_INK(n == 2 ? KT_COLOR_ACCENT : KT_COLOR_MUTED, 0));
    all.at += indent + n;
    flow(p, all, x + (int)n, x + (int)n, KT_INK(KT_COLOR_TEXT, 0));
    return after(all);
}

static const char *draw_quote(struct page *p, struct range line) {
    int row = p->row;
    struct range text = {line.at + 1, line.end};
    flow(p, text, 2, 2, KT_INK(KT_COLOR_MUTED, KT_ITALIC));
    for (; row < p->row; row++) {
        int y = screen_row(p, row);
        if (y >= 0) kt_put(p->canvas, p->area.x, y, 0x2502, KT_INK(KT_COLOR_FAINT, 0));
    }
    return after(line);
}

/* Code between fences stands in a well, one row a line, cut at the edge. A
 * fence that is never closed runs to the end, as in text still arriving. */
static const char *draw_code(struct page *p, struct range line) {
    char language[16] = "";
    size_t indent = indent_of(line), n;
    const char *name = line.at + indent + 3;
    for (n = 0; name + n < line.end && !gap(name[n]) && n + 1 < sizeof(language); n++) language[n] = name[n];
    language[n] = '\0';
    while (*after(line)) {
        int y = screen_row(p, p->row);
        line = line_at(after(line));
        if (fence(line)) break;
        if (indent && indent_of(line) >= indent) line.at += indent;
        if (y >= 0) {
            kt_fill(p->canvas, (struct kt_rect){p->area.x, y, p->area.width, 1}, KT_STYLE(KT_COLOR_TEXT, KT_COLOR_SUNKEN, 0));
            kt_code_line(p->canvas, (struct kt_rect){p->area.x + 1, y, p->area.width - 2, 1}, line.at,
                         (size_t)(line.end - line.at), language);
        }
        p->row++;
    }
    return after(line);
}

static const char *draw_rule(struct page *p, struct range line) {
    int y = screen_row(p, p->row);
    if (y >= 0) kt_rule(p->canvas, (struct kt_rect){p->area.x, y, p->area.width, 1}, NULL, KT_INK(KT_COLOR_BORDER, 0));
    p->row++;
    return after(line);
}

/* A table's row as it is written. */
static const char *draw_verbatim(struct page *p, struct range line) {
    int y = screen_row(p, p->row);
    if (y >= 0) kt_code_line(p->canvas, (struct kt_rect){p->area.x, y, p->area.width, 1}, line.at,
                             (size_t)(line.end - line.at), NULL);
    p->row++;
    return after(line);
}

static const char *draw_block(struct page *p, struct range line) {
    int level = heading_level(line);
    struct range all;
    if (fence(line)) return draw_code(p, line);
    if (level) return draw_heading(p, line, level);
    if (rule(line)) return draw_rule(p, line);
    if (marker(line)) return draw_item(p, line);
    if (quoted(line)) return draw_quote(p, line);
    if (table(line)) return draw_verbatim(p, line);
    all = paragraph(line);
    flow(p, all, 0, 0, KT_INK(KT_COLOR_TEXT, 0));
    return after(all);
}

int kt_markdown(struct kt_canvas *canvas, struct kt_rect area, const char *text, int first) {
    struct page p = {canvas, area, first, 0};
    bool space = false;          /* a blank line is owed before the next block */
    if (area.width < 1) return 0;
    while (*text) {
        struct range line = line_at(text);
        if (blank_line(line)) { space = p.row > 0; text = after(line); continue; }
        if (space) p.row++;
        space = false;
        text = draw_block(&p, line);
    }
    return p.row;
}
