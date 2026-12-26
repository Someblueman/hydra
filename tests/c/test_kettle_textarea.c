#include "kettle/components.h"
#include "kettle/testing.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The text area in a running program: real keys, pastes and clicks. */

struct notes { struct kt_textarea area; char text[64]; int submitted; };
static struct notes notes;
static struct kt_test *test;

static void check_at(bool passed, const char *what, int line) {
    if (passed) return;
    fprintf(stderr, "FAIL tests/c/test_kettle_textarea.c:%d: %s\n[%s] at %zu\n%s\n", line, what, notes.text,
            notes.area.cursor, test ? kt_test_screen(test) : "");
    exit(1);
}
#define CHECK(condition) check_at((condition), #condition, __LINE__)

static struct kt_rect place(int columns, int rows) { return (struct kt_rect){0, 0, columns, rows}; }

static bool update(void *model, const struct kt_msg *msg, struct kt_cmds *cmds) {
    struct notes *n = model;
    enum kt_textarea_result result;
    if (msg->type == KT_MSG_RESIZE) kt_textarea_place(&n->area, place(msg->u.resize.columns, msg->u.resize.rows));
    result = kt_textarea_update(&n->area, msg, cmds);
    n->submitted += result == KT_TEXTAREA_SUBMITTED;
    return result != KT_TEXTAREA_IGNORED;
}

static void view(const void *model, struct kt_frame *frame) {
    struct kt_canvas *canvas = kt_frame_canvas(frame);
    kt_textarea_view(&((const struct notes *)model)->area, canvas, place(canvas->width, canvas->height));
}

static const struct kt_app app = {NULL, update, view};

static void start(const char *text, int columns, int rows) {
    struct kt_options options = {0};
    options.bracketed_paste = true;
    options.escape_ms = 10;
    options.mouse = true;
    if (test) kt_test_free(test);
    memset(&notes, 0, sizeof(notes));
    snprintf(notes.text, sizeof(notes.text), "%s", text);
    kt_textarea_init(&notes.area, notes.text, sizeof(notes.text));
    notes.area.focused = true;
    test = kt_test_new(&app, &notes, columns, rows, &options);
    CHECK(test != NULL);
}

static bool cursor_is(int x, int y) {
    int cx = -1, cy = -1;
    return kt_textarea_cursor(&notes.area, &cx, &cy) && cx == x && cy == y;
}
static bool text_is(const char *text) { return !strcmp(notes.text, text) && notes.area.length == strlen(text); }

#define BAR "\xe2\x94\x83 "

static void typing_and_wrapping(void) {
    start("", 13, 4);                       /* ten columns of text */
    notes.area.placeholder = "A note";
    kt_test_resize(test, 13, 5);
    CHECK(!strcmp(kt_test_row(test, 0), BAR "A note") && kt_textarea_height(&notes.area, 13) == 1);
    kt_test_type(test, "one two three");
    CHECK(!strcmp(kt_test_row(test, 0), BAR "one two") && !strcmp(kt_test_row(test, 1), BAR "three"));
    CHECK(cursor_is(7, 1));
    kt_test_type(test, "\n");               /* ctrl+j */
    CHECK(text_is("one two three\n") && cursor_is(2, 2) && kt_textarea_height(&notes.area, 13) == 3);
    kt_test_type(test, "abcdefghijklm");
    CHECK(!strcmp(kt_test_row(test, 2), BAR "abcdefghij") && !strcmp(kt_test_row(test, 3), BAR "klm"));
    kt_test_type(test, "\r");
    CHECK(notes.submitted == 1 && text_is("one two three\nabcdefghijklm"));
    kt_test_type(test, "\025");             /* ctrl+u: this line only */
    CHECK(text_is("one two three\n"));
    kt_test_type(test, "\177\027");         /* the line break, then a word */
    CHECK(text_is("one two "));
}

static void moving(void) {
    start("first line\nab\nthird line", 20, 5);
    CHECK(cursor_is(12, 2));
    kt_test_type(test, "\033[A");           /* up: the short line's end */
    CHECK(cursor_is(4, 1));
    kt_test_type(test, "\033[A");           /* the column is remembered */
    CHECK(cursor_is(12, 0));
    kt_test_type(test, "\001x\005y");       /* start and end of the line */
    CHECK(text_is("xfirst liney\nab\nthird line"));
    kt_test_type(test, "\033[A\033[A\033[B\033[B\033[B\033[Bz");
    CHECK(text_is("xfirst liney\nab\nthird linez"));
    kt_test_type(test, "\033[<0;4;2M");     /* a click between a and b */
    CHECK(cursor_is(3, 1));
    kt_test_type(test, "\033[<0;19;2M");    /* past the end of the line */
    CHECK(cursor_is(4, 1));
    kt_test_type(test, "\033[<0;9;5M");     /* below the text: its last row */
    CHECK(cursor_is(8, 2));
    kt_test_type(test, "\001\013");         /* ctrl+k: to the end of the line */
    CHECK(text_is("xfirst liney\nab\n") && cursor_is(2, 2));
}

static void scrolling(void) {
    start("1\n2\n3\n4\n5", 10, 3);
    CHECK(!strcmp(kt_test_row(test, 0), BAR "3") && cursor_is(3, 2));
    kt_test_type(test, "\033[A\033[A\033[A");
    CHECK(!strcmp(kt_test_row(test, 0), BAR "2") && cursor_is(3, 0));
    kt_test_type(test, "\033[B\033[B\033[B\025\177\025\177");   /* two lines go: the text comes back */
    CHECK(text_is("1\n2\n3") && !strcmp(kt_test_row(test, 0), BAR "1"));
}

static void pasting(void) {
    char wide[80];
    start("", 13, 4);
    kt_test_type(test, "\033[200~a\r\nb\rc\td\033[201~");
    CHECK(text_is("a\nb\nc d"));
    kt_textarea_set(&notes.area, "\xe7\x95\x8c\xe9\x9d\xa2\xe7\x95\x8c\xe9\x9d\xa2\xe7\x95\x8c\xe9\x9d\xa2");
    CHECK(kt_textarea_height(&notes.area, 13) == 2 && cursor_is(4, 1));
    kt_test_type(test, "\177\033[D");
    CHECK(text_is("\xe7\x95\x8c\xe9\x9d\xa2\xe7\x95\x8c\xe9\x9d\xa2\xe7\x95\x8c") && cursor_is(10, 0));
    memset(wide, 'x', sizeof(wide));
    kt_textarea_set(&notes.area, NULL);
    CHECK(kt_textarea_insert(&notes.area, wide, sizeof(wide)) && notes.area.length == sizeof(notes.text) - 1);
    CHECK(!kt_textarea_insert(&notes.area, "y", 1));
    kt_test_type(test, "y");
    CHECK(notes.area.length == sizeof(notes.text) - 1);
    notes.area.focused = false;
    CHECK(!cursor_is(0, 0));
}

/* Whatever is typed at whatever size, the text stays whole and the cursor
 * is drawn inside the area on the character it stands for. */
static void anything(void) {
    static const char *const keys[] = {"a", "bc ", " ", "\xe7\x95\x8c", "\n", "\177", "\033[A", "\033[B", "\033[C", "\033[D",
                                       "\001", "\005", "\013", "\025", "\027", "\033[H", "\033[3~", "word"};
    unsigned seed = 7;
    int i;
    start("", 12, 4);
    for (i = 0; i < 20000; i++) {
        int x, y;
        seed = seed * 1103515245U + 12345U;
        if (!(seed >> 16 & 63U)) kt_test_resize(test, 5 + (int)(seed >> 8 & 15U), 1 + (int)(seed >> 24 & 3U));
        kt_test_type(test, keys[(seed >> 16) % (sizeof(keys) / sizeof(keys[0]))]);
        CHECK(notes.area.length == strlen(notes.text) && notes.area.cursor <= notes.area.length);
        CHECK(((unsigned char)notes.text[notes.area.cursor] & 0xc0U) != 0x80U);
        CHECK(kt_textarea_cursor(&notes.area, &x, &y) && x >= 2 && x < notes.area.area.width && y >= 0 &&
              y < notes.area.area.height);
    }
}

int main(void) {
    typing_and_wrapping();
    moving();
    scrolling();
    pasting();
    anything();
    kt_test_free(test);
    puts("text area: typing, wrapping, moving, scrolling, pasting passed");
    return 0;
}
