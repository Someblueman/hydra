#include "diff_page.h"
#include "../kettle/markdown.h"
#include "diff.h"
#include <limits.h>
/* Drawing the diff page: see diff_page.h. */

#define DIFF_WIDE 100

/* The code area of this frame: where text starts, and how wide it is. */
struct code { struct kt_rect r; int digits, text, width; bool both; };

static void rest(struct app *app, struct kt_rect r, struct kt_style style, const char *text) {
    kt_text_aligned(&app->frame, r, text, KT_ALIGN_RIGHT, style);
}

static const char *plural(size_t n) { return n == 1U ? "" : "s"; }
static const char *minus(const struct app *app) { return app->ascii ? "-" : "\xe2\x88\x92"; }

/* ---- the files ----------------------------------------------------------------- */

/* DIR in a quiet tone, then NAME; a long directory loses its start. */
static void draw_path(struct app *app, struct kt_rect r, const char *path, struct kt_style name_style) {
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
    char directory[SOURCE_TEXT];
    int width;
    text_set(directory, sizeof(directory), "%.*s", (int)(name - path), path);
    if (kt_text_width(path) > r.width) directory[0] = '\0';
    width = kt_text_width(directory);
    kt_text(&app->frame, r, directory, KT_MUTED);
    kt_text(&app->frame, (struct kt_rect){r.x + width, r.y, r.width - width, 1}, name, name_style);
}

/* "+41 -3" with its right end at the end of r; returns its width. */
static int draw_counts(struct app *app, struct kt_rect r, unsigned added, unsigned removed) {
    char plus[24], less[24];
    int a, b;
    text_set(plus, sizeof(plus), "+%u", added);
    text_set(less, sizeof(less), "%s%u", minus(app), removed);
    a = kt_text_width(plus); b = kt_text_width(less);
    if (a + b + 1 > r.width) return 0;
    kt_text(&app->frame, (struct kt_rect){r.x + r.width - a - b - 1, r.y, a, 1}, plus, added ? KT_SUCCESS : KT_FAINT);
    kt_text(&app->frame, (struct kt_rect){r.x + r.width - b, r.y, b, 1}, less, removed ? KT_DANGER : KT_FAINT);
    return a + b + 1;
}

/* Five squares: how much of the change adds, how much removes, and by its
 * filled part how big it is beside the largest file. */
static void draw_share(struct app *app, int x, int y, const struct diff_file *f, unsigned largest) {
    static const char plain[] = "+-.";
    const struct kt_style tones[] = {KT_SUCCESS, KT_DANGER, KT_FAINT};
    unsigned total = f->added + f->removed, filled, green, i;
    if (!total || !largest) return;
    filled = 1U + total * 4U / largest;
    green = (f->added * filled + total / 2U) / total;
    for (i = 0; i < 5U; i++) {
        unsigned part = (i >= green) + (unsigned)(i >= filled);
        kt_put(&app->frame, x + (int)i, y, app->ascii ? (uint32_t)plain[part] : 0x25A0U, tones[part]);
    }
}

static size_t file_notes(const struct native_diff *p, const struct diff_file *f) {
    size_t i, count = 0;
    for (i = 0; i < p->note_count; i++) count += !strcmp(p->notes[i].path, f->path);
    return count;
}

static const char *file_state(const struct diff_file *f) {
    return f->status == 'A' ? "new" : f->status == 'D' ? "deleted" : f->status == 'R' ? "renamed" : "";
}

static void draw_file(struct app *app, struct kt_rect r, const struct diff_file *f, unsigned largest, bool selected) {
    const struct native_diff *p = app->diff;
    size_t notes = file_notes(p, f);
    char text[64] = "";
    int counts = draw_counts(app, (struct kt_rect){r.x, r.y, r.width - 1, 1}, f->added, f->removed);
    draw_path(app, (struct kt_rect){r.x + 2, r.y, r.width - counts - 4, 1}, f->path, selected ? KT_STRONG : KT_BASE);
    draw_share(app, r.x + 2, r.y + 1, f, largest);
    text_set(text, sizeof(text), "%s%s%s", file_state(f), *file_state(f) && diff_file_seen(p, f) ? dot(app) : "",
             diff_file_seen(p, f) ? "seen" : "");
    kt_text(&app->frame, (struct kt_rect){r.x + 9, r.y + 1, r.width - 10, 1}, text, KT_MUTED);
    if (notes) {
        text_set(text, sizeof(text), "%zu note%s", notes, plural(notes));
        rest(app, (struct kt_rect){r.x + 9, r.y + 1, r.width - 10, 1}, KT_WARNING, text);
    }
    if (selected) selection_mark(app, r, true);
}

static void base_text(const struct app *app, char *out, size_t size) {
    const struct diff *d = app->diff->diff;
    if (d->base_name[0]) text_set(out, size, "compared with %s", d->base_name);
    else text_set(out, size, "compared with commit %.8s", d->base);
}

static void draw_files(struct app *app, struct kt_rect r) {
    struct native_diff *p = app->diff;
    const struct diff *d = p->diff;
    size_t now = diff_file_of(d, p->cursor), rows = r.height > 5 ? (size_t)(r.height - 5) / 2U : 1U, i;
    unsigned largest = 0;
    char text[256];
    kt_text(&app->frame, (struct kt_rect){r.x + 2, r.y, r.width - 3, 1}, p->branch, KT_TITLE);
    base_text(app, text, sizeof(text));
    kt_text(&app->frame, (struct kt_rect){r.x + 2, r.y + 1, r.width - 3, 1}, text, KT_MUTED);
    text_set(text, sizeof(text), "%zu file%s", d->file_count, plural(d->file_count));
    kt_text(&app->frame, (struct kt_rect){r.x + 2, r.y + 2, r.width - 3, 1}, text, KT_BASE);
    (void)draw_counts(app, (struct kt_rect){r.x + 2, r.y + 2, r.width - 3, 1}, d->added, d->removed);
    if (now < p->file_top) p->file_top = now;
    if (now >= p->file_top + rows) p->file_top = now - rows + 1U;
    for (i = 0; i < d->file_count; i++) if (d->files[i].added + d->files[i].removed > largest) largest = d->files[i].added + d->files[i].removed;
    for (i = p->file_top; i < d->file_count && i < p->file_top + rows; i++) {
        struct kt_rect at = {r.x, r.y + 4 + 2 * (int)(i - p->file_top), r.width, 2};
        draw_file(app, at, &d->files[i], largest, i == now);
        record_hit(app, at, i);
    }
    if (p->file_top + rows < d->file_count) {
        text_set(text, sizeof(text), "%zu more", d->file_count - p->file_top - rows);
        rest(app, (struct kt_rect){r.x, r.y + r.height - 1, r.width - 1, 1}, KT_FAINT, text);
    }
}

/* ---- the lines ------------------------------------------------------------------- */

/* The columns text takes as kt_code_line draws it, counted until they are
 * more than most. */
static int columns(const char *text, size_t length, int most) {
    size_t at = 0;
    int column = 0;
    while (at < length && column <= most) {
        uint32_t cp;
        size_t used = kt_utf8_decode(text + at, length - at, &cp);
        int width;
        if (!used) break;
        at += used;
        if (cp == '\t') { column += 4 - column % 4; continue; }
        width = kt_codepoint_width(cp);
        column += width > 0 ? width : cp < 32U ? 1 : 0;
    }
    return column;
}

static int note_rows(const struct diff_note *n, const struct code *k) {
    return 2 + kt_paragraph_height(n->text, k->width - 4);
}

static bool written_here(const struct native_diff *p, size_t line) { return p->writing && line == p->cursor; }

static int draft_rows(const struct native_diff *p, const struct code *k) {
    int rows = kt_textarea_height(&p->input, k->width - 4);
    return 2 + (rows < 2 ? 2 : rows > 8 ? 8 : rows);
}

static int text_rows(const struct diff *d, const struct code *k, size_t line) {
    struct diff_line *l = &d->lines[line];
    int width;
    if (!l->columns) l->columns = 1U + (l->kind == DIFF_GAP ? 0U : (uint32_t)columns(d->text + l->text, l->length, INT_MAX));
    width = (int)(l->columns - 1U);
    return width <= k->width ? 1 : (width + k->width - 1) / k->width;
}

/* The rows a line takes, with its notes. */
static int line_rows(const struct native_diff *p, const struct code *k, size_t line) {
    int rows = text_rows(p->diff, k, line);
    size_t i;
    if (written_here(p, line)) return rows + draft_rows(p, k);
    for (i = 0; i < p->note_count; i++) if (p->notes[i].line == line) rows += note_rows(&p->notes[i], k);
    return rows;
}

/* Scrolls so that the cursor's line shows whole, with some lines around it
 * where there is room. */
static void scroll_to_cursor(struct native_diff *p, const struct code *k, const struct diff_file *f) {
    int height = k->r.height, room, rows;
    size_t line;
    if (p->top < f->first || p->top >= f->first + f->count) p->top = f->first;
    if (p->cursor < p->top + 2U) p->top = p->cursor > f->first + 2U ? p->cursor - 2U : f->first;
    room = height - line_rows(p, k, p->cursor) - (height > 12 ? 2 : 0);
    for (line = p->cursor; line > p->top; line--) {
        rows = line_rows(p, k, line - 1U);
        if (rows > room) { p->top = line; return; }
        room -= rows;
    }
}

/* The ground of a changed line, and of the part that changed (strong).
 * scripts/visual_review/themes.py knows the percentages. */
static kt_color ground(const struct app *app, enum diff_kind kind, bool strong) {
    if (!app->rich || (kind != DIFF_ADDED && kind != DIFF_REMOVED)) return KT_KEEP;
    if (kind == DIFF_ADDED) return KT_BLEND(KT_TOKEN_SURFACE, KT_TOKEN_SUCCESS, strong ? 26 : 10);
    return KT_BLEND(KT_TOKEN_SURFACE, KT_TOKEN_DANGER, strong ? 28 : 11);
}

/* Text wrapped at the width, and the part of it that changed marked. */
static void draw_code(struct app *app, const struct code *k, int y, size_t index, int rows, const char *language) {
    const struct diff *d = app->diff->diff;
    const struct diff_line *l = &d->lines[index];
    const char *text = d->text + l->text;
    struct kt_canvas view;
    struct kt_style mark = app->rich ? KT_STYLE(KT_COLOR_TEXT, ground(app, l->kind, true), 0) : KT_STYLE(KT_KEEP, KT_KEEP, KT_UNDERLINE);
    int row, shown, from, to;
    if (rows > k->r.y + k->r.height - y) rows = k->r.y + k->r.height - y;
    if (!kt_canvas_view(&view, &app->frame, (struct kt_rect){k->text, y, k->width, rows})) return;
    kt_code_rows(&view, (struct kt_rect){0, 0, k->width, rows}, text, l->length, language);
    if (!l->marked) return;
    shown = rows * k->width;
    from = columns(text, l->mark, shown); to = columns(text, l->mark + l->marked, shown);
    for (row = 0; row < rows; row++) kt_restyle(&view, (struct kt_rect){from - row * k->width, row, to - from, 1}, mark);
}

static void draw_number(struct app *app, const struct code *k, int x, int y, int number, struct kt_style style) {
    char text[16];
    if (!number) return;
    snprintf(text, sizeof(text), "%*d", k->digits, number);
    kt_text(&app->frame, (struct kt_rect){x, y, k->digits, 1}, text, style);
}

static void draw_gap(struct app *app, const struct code *k, int y, const struct diff_line *l) {
    char text[TEXT];
    text_set(text, sizeof(text), "%s %d unchanged line%s%s%.*s", app->ascii ? "..." : "\xe2\x8b\xaf", l->before, plural((size_t)l->before),
             l->length ? dot(app) : "", (int)l->length, app->diff->diff->text + l->text);
    kt_fill(&app->frame, (struct kt_rect){k->r.x, y, k->r.width, 1}, KT_STYLE(KT_COLOR_TEXT, KT_COLOR_RAISED, 0));
    kt_text(&app->frame, (struct kt_rect){k->text, y, k->width, 1}, text, KT_INK(KT_COLOR_MUTED, 0));
}

/* The line's numbers, and + or - for a changed one. */
static void draw_gutter(struct app *app, const struct code *k, int y, const struct diff_line *l, bool cursor) {
    struct kt_style number = cursor ? KT_INK(KT_COLOR_TEXT, KT_BOLD) : KT_INK(KT_COLOR_FAINT, 0);
    int x = k->r.x + 1;
    if (k->both) { draw_number(app, k, x, y, l->before, number); x += k->digits + 1; }
    draw_number(app, k, x, y, k->both || l->after ? l->after : l->before, number);
    if (diff_changed(l)) kt_text(&app->frame, (struct kt_rect){k->text - 2, y, 1, 1}, l->kind == DIFF_ADDED ? "+" : minus(app),
                                 KT_INK(l->kind == DIFF_ADDED ? KT_COLOR_SUCCESS : KT_COLOR_DANGER, KT_BOLD));
}

static void draw_line(struct app *app, const struct code *k, int y, size_t index, const char *language) {
    const struct diff_line *l = &app->diff->diff->lines[index];
    bool cursor = index == app->diff->cursor;
    int rows = text_rows(app->diff->diff, k, index);
    struct kt_rect all = {k->r.x, y, k->r.width, rows};
    if (all.y + all.height > k->r.y + k->r.height) all.height = k->r.y + k->r.height - all.y;
    if (l->kind == DIFF_GAP) { draw_gap(app, k, y, l); return; }
    if (diff_changed(l) && app->rich) kt_fill(&app->frame, all, KT_STYLE(KT_COLOR_TEXT, ground(app, l->kind, false), 0));
    if (cursor && !app->diff->writing) selection_mark(app, all, true);
    if (l->kind == DIFF_NOTICE) {
        kt_text(&app->frame, (struct kt_rect){k->text, y, k->width, 1}, app->diff->diff->text + l->text, KT_INK(KT_COLOR_MUTED, KT_ITALIC));
        return;
    }
    draw_gutter(app, k, y, l, cursor);
    draw_code(app, k, y, index, all.height, language);
}

/* A note under its line: a box as wide as the code. */
static struct kt_rect note_box(struct app *app, const struct code *k, int y, int height, kt_color edge, const char *title, const char *right) {
    struct kt_rect box = {k->text - 2, y, k->width + 2, height};
    struct kt_canvas view;
    int width = right ? kt_text_width(right) + 2 : 0;
    /* Its lower part may lie below the area. */
    if (!kt_canvas_view(&view, &app->frame, k->r)) return (struct kt_rect){0, 0, 0, 0};
    box.x -= k->r.x; box.y -= k->r.y;
    kt_fill(&view, box, KT_STYLE(KT_COLOR_TEXT, KT_COLOR_RAISED, 0));
    kt_box(&view, box, &kt_border_rounded, KT_STYLE(edge, KT_COLOR_RAISED, 0));
    kt_box_title(&view, box, title, KT_ALIGN_LEFT, KT_STYLE(edge, KT_COLOR_RAISED, KT_BOLD));
    if (width && width + 12 < box.width) {
        kt_fill(&view, (struct kt_rect){box.x + box.width - width - 2, box.y, width, 1}, KT_STYLE(KT_COLOR_MUTED, KT_COLOR_RAISED, 0));
        kt_text(&view, (struct kt_rect){box.x + box.width - width - 1, box.y, width - 2, 1}, right, KT_STYLE(KT_COLOR_MUTED, KT_COLOR_RAISED, 0));
    }
    return (struct kt_rect){box.x + k->r.x + 2, y + 1, box.width - 4, height - 2};
}

static int draw_note(struct app *app, const struct code *k, int y, const struct diff_note *n) {
    const struct diff_line *l = &app->diff->diff->lines[n->line];
    int height = note_rows(n, k), number = n->before ? l->before : l->after;
    bool moved = number != n->number;
    struct kt_canvas view;
    struct kt_rect in = note_box(app, k, y, height, n->sent ? KT_COLOR_MUTED : KT_COLOR_WARNING, moved ? "You, on a line that is gone" : "You",
                                 n->sent ? "sent" : "not sent");
    if (in.width > 0 && kt_canvas_view(&view, &app->frame, k->r)) {
        in.x -= k->r.x; in.y -= k->r.y;
        (void)kt_paragraph(&view, in, n->text, KT_INK(KT_COLOR_TEXT, 0));
    }
    return height;
}

static int draw_draft(struct app *app, const struct code *k, int y) {
    struct native_diff *p = app->diff;
    int height = draft_rows(p, k);
    struct kt_rect in = note_box(app, k, y, height, KT_COLOR_ACCENT, "Your note", NULL);
    if (in.width > 4 && in.y + in.height <= k->r.y + k->r.height) {
        kt_textarea_place(&p->input, in);
        kt_textarea_view(&p->input, &app->frame, in);
    }
    return height;
}

static const char *extension(const char *path) {
    const char *slash = strrchr(path, '/'), *point = strrchr(path, '.');
    return point && (!slash || point > slash) ? point + 1 : NULL;
}

static void draw_lines(struct app *app, const struct code *k, const struct diff_file *f) {
    struct native_diff *p = app->diff;
    int y = k->r.y, bottom = k->r.y + k->r.height;
    size_t line, i;
    scroll_to_cursor(p, k, f);
    for (line = p->top; line < f->first + f->count && y < bottom; line++) {
        int rows = text_rows(p->diff, k, line);
        draw_line(app, k, y, line, extension(f->path));
        record_hit(app, (struct kt_rect){k->r.x, y, k->r.width, y + rows > bottom ? bottom - y : rows}, p->diff->file_count + line);
        y += rows;
        if (written_here(p, line)) { if (y < bottom) y += draw_draft(app, k, y); continue; }
        for (i = 0; i < p->note_count && y < bottom; i++) if (p->notes[i].line == line) y += draw_note(app, k, y, &p->notes[i]);
    }
}

/* ---- the page --------------------------------------------------------------------- */

static void draw_title(struct app *app, struct kt_rect r, const struct diff_file *f, bool alone) {
    const struct native_diff *p = app->diff;
    unsigned number = diff_change_number(p->diff, p->cursor);
    char text[TEXT];
    int width;
    text_set(text, sizeof(text), "%schange %u of %u", diff_file_seen(p, f) ? app->ascii ? "seen / " : "seen \xc2\xb7 " : "", number ? number : 1U, f->changes);
    if (alone) {
        char where[96];
        text_set(where, sizeof(where), "file %zu of %zu%s", diff_file_of(p->diff, p->cursor) + 1U, p->diff->file_count, dot(app));
        if (f->changes) text_append(where, sizeof(where), "%s", text);
        copy_text(text, sizeof(text), where);
    } else if (!f->changes) text[0] = '\0';
    width = kt_text_width(text);
    if (width + 12 > r.width) width = 0;
    else rest(app, r, KT_MUTED, text);
    draw_path(app, (struct kt_rect){r.x, r.y, r.width - width - 2, 1}, f->path, KT_STRONG);
}

static struct code code_area(const struct app *app, struct kt_rect r, const struct diff_file *f) {
    const struct diff *d = app->diff->diff;
    struct code k;
    int most = 0, before;
    size_t i;
    for (i = f->first + f->count; i > f->first && !most; i--) {
        most = d->lines[i - 1U].after; before = d->lines[i - 1U].before;
        if (d->lines[i - 1U].kind != DIFF_GAP && before > most) most = before;
    }
    k.digits = most > 99999 ? 7 : most > 9999 ? 5 : most > 999 ? 4 : 3;
    k.r = r;
    k.both = r.width >= 70;
    k.text = r.x + 1 + (k.both ? 2 : 1) * (k.digits + 1) + 2;
    k.width = r.x + r.width - k.text - 1;
    if (k.width < 8) k.width = 8;
    return k;
}

/* One sentence in the middle, for a page without a diff. */
static void draw_empty(struct app *app, struct kt_rect r, const char *title, const char *text) {
    int y = r.y + r.height / 3;
    kt_text_aligned(&app->frame, (struct kt_rect){r.x, y, r.width, 1}, title, KT_ALIGN_CENTER, KT_STRONG);
    kt_text_aligned(&app->frame, (struct kt_rect){r.x, y + 2, r.width, 1}, text, KT_ALIGN_CENTER, KT_MUTED);
}

/* "git leaves out sub/ and 2 more". */
static void left_text(const struct diff *d, char *out, size_t size) {
    text_set(out, size, "git leaves out %s", d->left_name);
    if (d->left > 1U) text_append(out, size, " and %u more", d->left - 1U);
}

static bool draw_nothing(struct app *app, struct kt_rect r) {
    const struct native_diff *p = app->diff;
    char title[TEXT + 64], text[256];
    if (!p->diff) {
        text_set(title, sizeof(title), p->failed ? "The changes of %s could not be read" : "Reading the changes of %s", p->branch);
        draw_empty(app, r, title, p->failed ? "Hydra tries again by itself; ctrl+r reads them now" : "");
        return true;
    }
    if (!p->diff->error[0] && p->diff->line_count) return false;
    text_set(title, sizeof(title), p->diff->error[0] ? "The changes of %s cannot be shown" :
             p->diff->left ? "%s has changes git cannot compare" : "%s has changed nothing yet", p->branch);
    if (p->diff->error[0]) copy_text(text, sizeof(text), p->diff->error);
    else if (p->diff->left) left_text(p->diff, text, sizeof(text));
    else base_text(app, text, sizeof(text));
    draw_empty(app, r, title, text);
    return true;
}

void diff_render(struct app *app) {
    struct kt_canvas *c = &app->frame;
    int top = app->rows >= 30 ? 2 : 1, list = 0;
    struct kt_rect all = {0, top, c->width, c->height - top - 2}, right;
    const struct diff_file *f;
    struct code k;
    if (!app->diff || all.height < 4 || draw_nothing(app, all)) return;
    f = diff_file_now(app->diff);
    if (!f) return;
    if (app->cols >= DIFF_WIDE) list = app->cols >= 140 ? 40 : 34;
    if (list) {
        draw_files(app, (struct kt_rect){0, top, list, all.height});
        kt_ground(c, (struct kt_rect){0, top, list, all.height}, KT_COLOR_SURFACE, KT_COLOR_SUNKEN);
        if (!app->rich) kt_fill(c, (struct kt_rect){list, top, 1, all.height}, KT_BASE);
    }
    right = (struct kt_rect){list + 1, top, c->width - list - 1, all.height};
    draw_title(app, (struct kt_rect){right.x + 1, top, right.width - 2, 1}, f, !list);
    k = code_area(app, (struct kt_rect){right.x, top + 2, right.width, right.height - 2}, f);
    app->diff->page_rows = k.r.height;
    draw_lines(app, &k, f);
}

void diff_status(const struct app *app, char *out, size_t size) {
    const struct native_diff *p = app->diff;
    size_t unsent;
    if (!p || !p->diff || p->diff->error[0]) return;
    unsent = diff_notes_unsent(p);
    text_append(out, size, "%s%s", dot(app), p->branch);
    if (unsent) text_append(out, size, "%s%zu note%s not sent", dot(app), unsent, plural(unsent));
    if (p->diff->cut) text_append(out, size, "%sonly the first 6 MB are shown", dot(app));
    if (p->diff->left) {
        char left[TEXT];
        left_text(p->diff, left, sizeof(left));
        text_append(out, size, "%s%s", dot(app), left);
    }
}
