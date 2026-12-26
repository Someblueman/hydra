#include "component_internal.h"
#include "output_internal.h"
#include <string.h>

/* Several lines of editable text in caller storage. The rows on screen are
 * computed from the text whenever they are needed, so nothing about the
 * layout can go stale when the text or the width changes. */

#define EDITING "Editing"
enum { BAR = 2 };                 /* columns the bar at the left edge takes */

static const struct kt_binding textarea_keys[KT_TEXTAREA_ACTIONS] = {
    KT_UI_ROW(KT_TEXTAREA_LEFT, "text.left", "move", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_LEFT, 0), KT_UI_CHORD('b', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_RIGHT, "text.right", "move", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_RIGHT, 0), KT_UI_CHORD('f', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_UP, "text.up", "line", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_UP, 0), KT_UI_CHORD('p', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_DOWN, "text.down", "line", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_DOWN, 0), KT_UI_CHORD('n', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_WORD_LEFT, "text.word_left", "word", 1, EDITING, -1, 2,
              KT_UI_CHORD('b', KT_MOD_ALT), KT_UI_CHORD(KT_KEY_LEFT, KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_WORD_RIGHT, "text.word_right", "word", 1, EDITING, -1, 2,
              KT_UI_CHORD('f', KT_MOD_ALT), KT_UI_CHORD(KT_KEY_RIGHT, KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_HOME, "text.home", "start of line", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_HOME, 0), KT_UI_CHORD('a', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_END, "text.end", "end of line", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_END, 0), KT_UI_CHORD('e', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_BACKSPACE, "text.backspace", "delete back", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_BACKSPACE, 0), KT_UI_CHORD('h', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_DELETE, "text.delete", "delete", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_DELETE, 0), KT_UI_CHORD('d', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_DELETE_WORD, "text.delete_word", "delete word", 1, EDITING, -1, 2,
              KT_UI_CHORD(KT_KEY_BACKSPACE, KT_MOD_ALT), KT_UI_CHORD('w', KT_MOD_CTRL)),
    KT_UI_ROW(KT_TEXTAREA_DELETE_START, "text.delete_start", "delete to start of line", 1, EDITING, -1, 1,
              KT_UI_CHORD('u', KT_MOD_CTRL), KT_UI_NO_CHORD),
    KT_UI_ROW(KT_TEXTAREA_DELETE_END, "text.delete_end", "delete to end of line", 1, EDITING, -1, 1,
              KT_UI_CHORD('k', KT_MOD_CTRL), KT_UI_NO_CHORD),
    KT_UI_ROW(KT_TEXTAREA_NEWLINE, "text.newline", "new line", 1, EDITING, 1, 2,
              KT_UI_CHORD('j', KT_MOD_CTRL), KT_UI_CHORD(KT_KEY_ENTER, KT_MOD_ALT)),
    KT_UI_ROW(KT_TEXTAREA_SUBMIT, "text.submit", "submit", 1, EDITING, 2, 1,
              KT_UI_CHORD(KT_KEY_ENTER, 0), KT_UI_NO_CHORD),
};

/* ---- rows ---------------------------------------------------------------- */

/* One row as drawn: bytes from `at` to `end`; the next one starts at `next`,
 * past the line break or the blank the row was broken at. */
struct text_row { size_t at, end, next; };

/* Columns for text: the area less the bar and one cell for the cursor. */
static int room_in(int width) { return width - BAR - 1 > 1 ? width - BAR - 1 : 1; }

static struct text_row row_from(const struct kt_textarea *t, size_t at, int room) {
    const char *line = memchr(t->buffer + at, '\n', t->length - at);
    size_t stop = line ? (size_t)(line - t->buffer) : t->length, end = at + kt_text_fit(t->buffer + at, stop - at, room, NULL);
    struct text_row row = {at, stop, line ? stop + 1 : stop};
    size_t blank;
    if (end >= stop) return row;
    if (end == at) end = kt_ui_after(t->buffer, stop, at);   /* wider than the row */
    for (blank = end; blank > at && t->buffer[blank] != ' '; blank--) {}
    row.end = blank > at ? blank : end;
    row.next = blank > at ? blank + 1 : end;
    return row;
}

/* A text that ends in the break after a full row has an empty row last. */
static bool last_row(const struct kt_textarea *t, struct text_row row) { return row.end >= t->length; }

/* The row the cursor is on, and that row's number. */
static struct text_row cursor_row(const struct kt_textarea *t, int room, int *number) {
    struct text_row row = row_from(t, 0, room);
    *number = 0;
    while (!last_row(t, row) && row.next <= t->cursor) { row = row_from(t, row.next, room); ++*number; }
    return row;
}

static struct text_row row_number(const struct kt_textarea *t, int room, int number) {
    struct text_row row = row_from(t, 0, room);
    while (number-- > 0 && !last_row(t, row)) row = row_from(t, row.next, room);
    return row;
}

int kt_textarea_height(const struct kt_textarea *t, int width) {
    struct text_row row = row_from(t, 0, room_in(width));
    int rows = 1;
    for (; !last_row(t, row); rows++) row = row_from(t, row.next, room_in(width));
    return rows;
}

static void keep_cursor_visible(struct kt_textarea *t) {
    int number, rows = kt_textarea_height(t, t->area.width), height = t->area.height;
    if (height < 1) return;
    (void)cursor_row(t, room_in(t->area.width), &number);
    if (t->top > number) t->top = number;
    if (t->top < number - height + 1) t->top = number - height + 1;
    /* After a deletion the rows above come back into the area. */
    if (t->top > rows - height) t->top = rows > height ? rows - height : 0;
}

/* ---- editing ------------------------------------------------------------- */

static enum kt_textarea_result moved(struct kt_textarea *t, size_t cursor) {
    t->cursor = cursor;
    t->goal = -1;
    keep_cursor_visible(t);
    return KT_TEXTAREA_HANDLED;
}

static enum kt_textarea_result changed(struct kt_textarea *t) { (void)moved(t, t->cursor); return KT_TEXTAREA_CHANGED; }

static bool insert_scalar(struct kt_textarea *t, uint32_t cp) {
    char bytes[4];
    size_t n = kt_utf8_encode(cp, bytes);
    if (t->length + n + 1 > t->capacity) return false;
    memmove(t->buffer + t->cursor + n, t->buffer + t->cursor, t->length - t->cursor + 1);
    memcpy(t->buffer + t->cursor, bytes, n);
    t->length += n;
    t->cursor += n;
    return true;
}

/* "\r\n" and a bare "\r", as terminals paste them, are one line break. */
bool kt_textarea_insert(struct kt_textarea *t, const char *bytes, size_t length) {
    size_t at = 0;
    bool any = false;
    while (at < length) {
        uint32_t cp;
        at += kt_next_scalar(bytes + at, length - at, &cp);
        if (cp == '\r') { cp = '\n'; at += at < length && bytes[at] == '\n'; }
        if (cp == '\t') cp = ' ';
        if ((cp < 0x20 && cp != '\n') || (cp >= 0x7f && cp < 0xa0)) continue;
        if (!insert_scalar(t, cp)) break;
        any = true;
    }
    if (any) (void)changed(t);
    return any;
}

void kt_textarea_set(struct kt_textarea *t, const char *text) {
    t->buffer[0] = '\0';
    t->length = t->cursor = 0;
    t->top = 0;
    if (text) (void)kt_textarea_insert(t, text, strlen(text));
    (void)changed(t);
}

static enum kt_textarea_result erase(struct kt_textarea *t, size_t from, size_t to) {
    if (to <= from) return KT_TEXTAREA_HANDLED;
    memmove(t->buffer + from, t->buffer + to, t->length - to + 1);
    t->length -= to - from;
    t->cursor = from;
    return changed(t);
}

/* The start and the end of the line, line breaks being its limits. */
static size_t line_start(const struct kt_textarea *t) {
    size_t at = t->cursor;
    while (at && t->buffer[at - 1] != '\n') at--;
    return at;
}
static size_t line_end(const struct kt_textarea *t) { return t->cursor + strcspn(t->buffer + t->cursor, "\n"); }

/* The position on a row nearest to a column from the left. A row broken
 * inside a word shares its end with the next one's start: stay before it. */
static size_t at_column(const struct kt_textarea *t, struct text_row row, int column) {
    size_t at = row.at + kt_text_fit(t->buffer + row.at, row.end - row.at, column < 0 ? 0 : column, NULL);
    return at == row.next && at > row.at && !last_row(t, row) ? kt_ui_before(t->buffer, at) : at;
}

static enum kt_textarea_result step_row(struct kt_textarea *t, int delta) {
    int number, room = room_in(t->area.width), goal;
    struct text_row row = cursor_row(t, room, &number);
    goal = t->goal >= 0 ? t->goal : kt_ui_columns(t->buffer, row.at, t->cursor);
    if (delta < 0 && !number) return moved(t, 0);
    if (delta > 0 && last_row(t, row)) return moved(t, t->length);
    (void)moved(t, at_column(t, row_number(t, room, number + delta), goal));
    t->goal = goal;
    return KT_TEXTAREA_HANDLED;
}

static enum kt_textarea_result perform(struct kt_textarea *t, int action) {
    const char *text = t->buffer;
    size_t at = t->cursor;
    switch (action) {
    case KT_TEXTAREA_LEFT: return moved(t, kt_ui_before(text, at));
    case KT_TEXTAREA_RIGHT: return moved(t, kt_ui_after(text, t->length, at));
    case KT_TEXTAREA_UP: return step_row(t, -1);
    case KT_TEXTAREA_DOWN: return step_row(t, 1);
    case KT_TEXTAREA_WORD_LEFT: return moved(t, kt_ui_word_left(text, at));
    case KT_TEXTAREA_WORD_RIGHT: return moved(t, kt_ui_word_right(text, t->length, at));
    case KT_TEXTAREA_HOME: return moved(t, line_start(t));
    case KT_TEXTAREA_END: return moved(t, line_end(t));
    case KT_TEXTAREA_BACKSPACE: return erase(t, kt_ui_before(text, at), at);
    case KT_TEXTAREA_DELETE: return erase(t, at, kt_ui_after(text, t->length, at));
    case KT_TEXTAREA_DELETE_WORD: return erase(t, kt_ui_word_left(text, at), at);
    case KT_TEXTAREA_DELETE_START: return erase(t, line_start(t), at);
    case KT_TEXTAREA_DELETE_END: return erase(t, at, line_end(t));
    case KT_TEXTAREA_NEWLINE: return insert_scalar(t, '\n') ? changed(t) : KT_TEXTAREA_HANDLED;
    case KT_TEXTAREA_SUBMIT: return KT_TEXTAREA_SUBMITTED;
    default: return KT_TEXTAREA_HANDLED;
    }
}

enum kt_textarea_result kt_textarea_update(struct kt_textarea *t, const struct kt_msg *msg, struct kt_cmds *cmds) {
    bool consumed;
    int action, x, y;
    (void)cmds;
    if (!t->focused) return KT_TEXTAREA_IGNORED;
    if (msg->type == KT_MSG_PASTE)
        return kt_textarea_insert(t, msg->u.paste.bytes, msg->u.paste.length) ? KT_TEXTAREA_CHANGED : KT_TEXTAREA_HANDLED;
    if (kt_ui_click(msg, t->area, &x, &y))
        return moved(t, at_column(t, row_number(t, room_in(t->area.width), t->top + y), x - BAR));
    action = kt_ui_action(t->keys, KT_TEXTAREA_ACTIONS, &t->chord, 1, msg, &consumed);
    if (action >= 0) return perform(t, action);
    if (consumed) return KT_TEXTAREA_HANDLED;
    if (msg->type == KT_MSG_KEY && kt_event_text(&msg->u.event))
        return insert_scalar(t, msg->u.event.key) ? changed(t) : KT_TEXTAREA_HANDLED;
    return KT_TEXTAREA_IGNORED;
}

struct kt_keymap kt_textarea_keymap(struct kt_textarea *t) { return (struct kt_keymap){t->keys, KT_TEXTAREA_ACTIONS}; }

void kt_textarea_init(struct kt_textarea *t, char *buffer, size_t capacity) {
    struct kt_textinput look;
    memset(t, 0, sizeof(*t));
    kt_textinput_init(&look, NULL, 0);
    t->style = look.style;
    t->buffer = buffer;
    t->capacity = capacity;
    t->goal = -1;
    memcpy(t->keys, textarea_keys, sizeof(textarea_keys));
    if (!memchr(buffer, '\0', capacity)) buffer[0] = '\0';
    t->length = t->cursor = strlen(buffer);
}

void kt_textarea_place(struct kt_textarea *t, struct kt_rect r) {
    t->area = r;
    keep_cursor_visible(t);
}

bool kt_textarea_cursor(const struct kt_textarea *t, int *x, int *y) {
    struct text_row row;
    int number;
    if (!t->focused) return false;
    row = cursor_row(t, room_in(t->area.width), &number);
    *x = t->area.x + BAR + kt_ui_columns(t->buffer, row.at, t->cursor);
    *y = t->area.y + number - t->top;
    return true;
}

/* ---- view ---------------------------------------------------------------- */

static void draw_row(const struct kt_textarea *t, struct kt_canvas *canvas, struct kt_rect r, struct text_row row) {
    int x = r.x + BAR;
    size_t at = row.at;
    while (at < row.end) {
        uint32_t cp;
        int width;
        at += kt_next_scalar(t->buffer + at, row.end - at, &cp);
        width = kt_put_scalar(canvas, r, x, cp, t->style.text);
        if (width < 0) return;
        x += width;
    }
}

void kt_textarea_view(const struct kt_textarea *t, struct kt_canvas *canvas, struct kt_rect r) {
    int room = room_in(r.width), y, number;
    struct text_row row = row_number(t, room, t->top), at_cursor = cursor_row(t, room, &number);
    if (r.width <= BAR || r.height < 1) return;
    kt_fill(canvas, r, t->style.field);
    for (y = 0; y < r.height; y++)
        kt_put(canvas, r.x, r.y + y, canvas->unicode ? 0x2503U : '|', t->focused ? t->style.prompt_focused : t->style.prompt);
    if (!t->length && t->placeholder)
        (void)kt_text_aligned(canvas, (struct kt_rect){r.x + BAR, r.y, r.width - BAR, 1}, t->placeholder, KT_ALIGN_LEFT,
                              t->style.placeholder);
    for (y = 0; y < r.height; y++) {
        draw_row(t, canvas, (struct kt_rect){r.x, r.y + y, r.width, 1}, row);
        if (last_row(t, row)) break;
        row = row_from(t, row.next, room);
    }
    y = number - t->top;
    if (t->focused && y >= 0 && y < r.height)
        kt_restyle(canvas, (struct kt_rect){r.x + BAR + kt_ui_columns(t->buffer, at_cursor.at, t->cursor), r.y + y, 1, 1},
                   t->style.cursor);
}
