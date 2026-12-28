#include "kettle/markdown.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Markdown laid out into rows, and source lines coloured by language. */

enum { WIDTH = 24, HEIGHT = 16 };
static struct kt_cell cells[WIDTH * HEIGHT];
static struct kt_canvas canvas;

static void check_at(bool passed, const char *what, int line) {
    int y, x;
    if (passed) return;
    fprintf(stderr, "FAIL tests/c/test_kettle_markdown.c:%d: %s\n", line, what);
    for (y = 0; y < HEIGHT; y++, fputc('\n', stderr))
        for (x = 0; x < WIDTH; x++) fputc(cells[y * WIDTH + x].glyph < 0x7f ? (int)cells[y * WIDTH + x].glyph : '#', stderr);
    exit(1);
}
#define CHECK(condition) check_at((condition), #condition, __LINE__)

static const struct kt_cell *cell(int x, int y) { return &cells[y * WIDTH + x]; }

/* Row y reads `text`; `#` stands for any scalar that is not ASCII. */
static bool row_is(int y, const char *text) {
    size_t i, n = strlen(text);
    for (i = 0; i < WIDTH; i++) {
        uint32_t glyph = cell((int)i, y)->glyph, want = i < n ? (uint32_t)(unsigned char)text[i] : ' ';
        if (glyph != want && !(want == '#' && glyph > 0x7e)) return false;
    }
    return true;
}

static int draw(const char *text, int first) {
    struct kt_rect all = {0, 0, WIDTH, HEIGHT};
    int rows;
    CHECK(kt_init(&canvas, cells, WIDTH * HEIGHT, WIDTH, HEIGHT, true));
    kt_clear(&canvas, KT_BASE);
    rows = kt_markdown(&canvas, all, text, first);
    CHECK(rows == kt_markdown(NULL, all, text, 0));
    return rows;
}

static void inline_text(void) {
    CHECK(draw("plain **bold** and *it* `x*y`", 0) == 1 && row_is(0, "plain bold and it x*y"));
    CHECK(cell(19, 0)->foreground == KT_COLOR_ACCENT);
    CHECK(!cell(0, 0)->attributes && cell(6, 0)->attributes == KT_BOLD && cell(9, 0)->attributes == KT_BOLD);
    CHECK(cell(15, 0)->attributes == KT_ITALIC && cell(11, 0)->attributes == 0);
    CHECK(draw("a * b ** c snake_case_name", 0) == 2 && row_is(0, "a * b ** c") && row_is(1, "snake_case_name"));
    CHECK(draw("an *open one, `too", 0) == 1 && row_is(0, "an *open one, `too"));
    CHECK(draw("\\*not\\* \\`it\\`", 0) == 1 && row_is(0, "*not* `it`"));
    CHECK(draw("[text](https://x.y)", 0) == 1 && row_is(0, "[text](https://x.y)"));
}

static void wrapping(void) {
    CHECK(draw("one two three four five\nsix", 0) == 2 && row_is(0, "one two three four five") && row_is(1, "six"));
    CHECK(draw("abcdefghijklmnopqrstuvwxyz0123", 0) == 2 && row_is(0, "abcdefghijklmnopqrstuvwx") && row_is(1, "yz0123"));
    CHECK(draw("aaaaaaaaaaaaaaaaaaaaaaa \xe7\x95\x8c\xe9\x9d\xa2", 0) == 2 && cell(0, 1)->glyph == 0x754c && cell(0, 1)->width == 2);
    CHECK(draw("", 0) == 0 && draw("\n\n", 0) == 0 && draw("a\n\n\n\nb\n\n", 0) == 3 && row_is(2, "b"));
}

static void blocks(void) {
    static const char text[] = "# Plan\n\nIntro\n- first thing that wraps over\n  carried on\n  1. deep\n> said\n\n---\n| a | b |\n";
    CHECK(draw(text, 0) == 10);
    CHECK(row_is(0, "Plan") && cell(0, 0)->attributes == KT_BOLD && cell(0, 0)->foreground == KT_COLOR_ACCENT);
    CHECK(row_is(2, "Intro") && row_is(3, "# first thing that wraps") && row_is(4, "  over carried on"));
    CHECK(row_is(5, "  1. deep") && row_is(6, "# said") && cell(2, 6)->attributes == KT_ITALIC);
    CHECK(row_is(8, "########################") && row_is(9, "| a | b |"));
    /* Scrolled: the same rows, moved up; past the end nothing. */
    CHECK(draw(text, 4) == 10 && row_is(0, "  over carried on") && row_is(1, "  1. deep"));
    CHECK(draw(text, 50) == 10 && row_is(0, ""));
}

static void code_blocks(void) {
    CHECK(draw("Run:\n```sh\nif true; then # why\n```\ndone", 0) == 3);
    CHECK(row_is(1, " if true; then # why") && cell(23, 1)->background == KT_COLOR_SUNKEN && row_is(2, "done"));
    CHECK(cell(1, 1)->foreground == KT_COLOR_ACCENT && cell(15, 1)->foreground == KT_COLOR_FAINT);
    CHECK(cell(4, 1)->foreground == KT_COLOR_TEXT && cell(0, 2)->background == KT_COLOR_SURFACE);
    CHECK(draw("```\nstill **arriving**", 0) == 1 && row_is(0, " still **arriving**"));
    CHECK(draw("```c", 0) == 0);
}

static void code(const char *text, const char *language) {
    kt_clear(&canvas, KT_BASE);
    kt_code_line(&canvas, (struct kt_rect){0, 0, WIDTH, 1}, text, strlen(text), language);
}

static void code_lines(void) {
    code("return x2 + 41; // no", "c");
    CHECK(cell(0, 0)->foreground == KT_COLOR_ACCENT && cell(7, 0)->foreground == KT_COLOR_TEXT);
    CHECK(cell(8, 0)->foreground == KT_COLOR_TEXT && cell(12, 0)->foreground == KT_COLOR_INFO);
    CHECK(cell(16, 0)->foreground == KT_COLOR_FAINT && cell(16, 0)->attributes == KT_ITALIC);
    code("f(\"a\\\"//b\") // c", "c");
    CHECK(cell(2, 0)->foreground == KT_COLOR_WARNING && cell(9, 0)->foreground == KT_COLOR_WARNING);
    CHECK(cell(10, 0)->foreground == KT_COLOR_TEXT && cell(12, 0)->foreground == KT_COLOR_FAINT);
    code("a /* 1 */ 2 /* x", "c");
    CHECK(cell(2, 0)->foreground == KT_COLOR_FAINT && cell(8, 0)->foreground == KT_COLOR_FAINT);
    CHECK(cell(10, 0)->foreground == KT_COLOR_INFO && cell(15, 0)->foreground == KT_COLOR_FAINT);
    code("a/ 1", "c");
    CHECK(cell(1, 0)->foreground == KT_COLOR_TEXT && cell(3, 0)->foreground == KT_COLOR_INFO);
    code("echo $# \"open", "sh");
    CHECK(cell(6, 0)->foreground == KT_COLOR_TEXT && cell(8, 0)->foreground == KT_COLOR_WARNING);
    code("return 41", "nonsense");
    CHECK(cell(0, 0)->foreground == KT_COLOR_TEXT && cell(7, 0)->foreground == KT_COLOR_TEXT);
    code("return", NULL);
    CHECK(cell(0, 0)->foreground == KT_COLOR_TEXT);
    code("\tx\ty", "c");
    CHECK(cell(4, 0)->glyph == 'x' && cell(8, 0)->glyph == 'y');
    code("\t\t\t\t\t\t\t\t\tlong", "c");                        /* past the edge */
    code("\"tail\\", "c");                                       /* ends in an escape */
    CHECK(row_is(0, "\"tail\\"));
    kt_clear(&canvas, KT_BASE);                                  /* the later columns of a wrapped line */
    kt_code_line(&canvas, (struct kt_rect){-10, 0, 10 + WIDTH, 1}, "\t\"\001\xe4\xb8\xad four\" x", 14U, "c");
    CHECK(row_is(0, "our\" x") && cell(0, 0)->foreground == KT_COLOR_WARNING && cell(5, 0)->foreground == KT_COLOR_TEXT);
}

/* A wrapped line shows what kt_code_line shows on each row alone, moved left
 * by the rows before it: the pieces keep their tones, and a wide character, a
 * tab, a joined emoji or a combining mark at an edge stays where it is. */
static void code_wrapped(void) {
    static const char *const texts[] = {"", "short", "\tint x = 41; /* a\tb */ return \"four\\\"\" // no",
        "\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\t\xe4\xb8\xad\xe4\xb8\xad",
        "e\xcc\x81" "e\xcc\x81" "e\xcc\x81" "e\xcc\x81" "e\xcc\x81" "e\xcc\x81\001\002 \xff\xe2\x82 12.5",
        "ab \xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9 \xf0\x9f\x87\xa9\xf0\x9f\x87\xaa \xe2\x9d\xa4\xef\xb8\x8f after it, \xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9 more"};
    static struct kt_cell wanted[WIDTH * HEIGHT];
    size_t i;
    int width, y;
    for (i = 0; i < 2U * sizeof(texts) / sizeof(texts[0]); i++) for (width = 1; width <= WIDTH - 3; width++) {
        const char *text = texts[i / 2U];
        struct kt_rect area = {2, 1, width, HEIGHT - 2};
        CHECK(kt_init(&canvas, cells, WIDTH * HEIGHT, WIDTH, HEIGHT, i % 2U == 0));
        kt_clear(&canvas, KT_BASE);
        for (y = 0; y < HEIGHT; y++) kt_text(&canvas, (struct kt_rect){0, y, WIDTH, 1}, "\xe4\xb8\xad under it \xe4\xb8\xad\xe4\xb8\xad", KT_DANGER);
        memcpy(wanted, cells, sizeof(cells));
        kt_code_rows(&canvas, area, text, strlen(text), "c");
        for (y = 0; y < area.height; y++) {
            struct kt_canvas all = canvas, row;
            all.cells = wanted;
            CHECK(kt_canvas_view(&row, &all, (struct kt_rect){area.x, area.y + y, width, 1}));
            kt_code_line(&row, (struct kt_rect){-y * width, 0, (y + 1) * width, 1}, text, strlen(text), "c");
        }
        CHECK(!memcmp(wanted, cells, sizeof(cells)));
    }
}

/* The time of a wrapped line grows with its length and not with its square:
 * this one takes some milliseconds, and seven seconds when every row begins
 * at the first character. The bound is far from both. */
static void code_long(void) {
    enum { ROWS = 4096, ACROSS = 256 };
    struct kt_cell *many = calloc((size_t)ROWS * ACROSS, sizeof(*many));
    char *text = malloc((size_t)ROWS * ACROSS);
    struct kt_canvas tall;
    clock_t began;
    CHECK(many && text && kt_init(&tall, many, (size_t)ROWS * ACROSS, ACROSS, ROWS, true));
    memset(text, 'x', (size_t)ROWS * ACROSS);
    began = clock();
    kt_code_rows(&tall, (struct kt_rect){0, 0, ACROSS, ROWS}, text, (size_t)ROWS * ACROSS, NULL);
    CHECK(clock() - began < 2 * CLOCKS_PER_SEC);
    CHECK(many[0].glyph == 'x' && many[(size_t)ROWS * ACROSS - 1U].glyph == 'x');
    free(many); free(text);
}

int main(void) {
    inline_text();
    wrapping();
    blocks();
    code_blocks();
    code_lines();
    code_wrapped();
    code_long();
    puts("markdown: inline text, wrapping, blocks and code passed");
    return 0;
}
