#include "kettle/components.h"
#include "kettle/effects.h"
#include "kettle/testing.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Blended colours, shadows, joined paths, node cards and the shared clock. */

static void check_at(bool passed, const char *what, int line) {
    if (passed) return;
    fprintf(stderr, "FAIL tests/c/test_kettle_effects.c:%d: %s\n", line, what);
    exit(1);
}
#define CHECK(condition) check_at((condition), #condition, __LINE__)

static struct kt_cell cells[40 * 8];
static struct kt_canvas canvas;

static void blank(bool unicode) {
    CHECK(kt_init(&canvas, cells, sizeof(cells) / sizeof(cells[0]), 40, 8, unicode));
    kt_clear(&canvas, KT_BASE);
}
static const struct kt_cell *cell(int x, int y) { return &cells[y * 40 + x]; }

/* Row y of an ASCII canvas, the blanks after its text aside. */
static bool row_is(int y, const char *text) {
    size_t i, n = strlen(text);
    for (i = 0; i < 40; i++) if (cell((int)i, y)->glyph != (i < n ? (uint32_t)(unsigned char)text[i] : ' ')) return false;
    return true;
}

static kt_color painted(kt_color color, const struct kt_theme *theme, enum kt_profile profile) {
    struct kt_paint paint = {theme, profile};
    return kt_style_resolve(KT_STYLE(color, KT_DEFAULT, 0), &paint).fg;
}

static void blends(void) {
    static const struct kt_theme two = {"two", {[KT_TOKEN_TEXT] = {KT_HEX(0x000000), 0, 0, 0, 0},
                                                [KT_TOKEN_MUTED] = {KT_HEX(0x6496c8), 0, 0, 0, 0}}};
    kt_color quarter = KT_BLEND(KT_TOKEN_TEXT, KT_TOKEN_MUTED, 25), most = KT_BLEND(KT_TOKEN_TEXT, KT_TOKEN_MUTED, 75);
    CHECK(painted(quarter, &two, KT_PROFILE_TRUECOLOR) == KT_HEX(0x192532));
    CHECK(painted(KT_BLEND(KT_TOKEN_TEXT, KT_TOKEN_MUTED, 0), &two, KT_PROFILE_TRUECOLOR) == KT_HEX(0));
    CHECK(painted(KT_BLEND(KT_TOKEN_TEXT, KT_TOKEN_MUTED, 120), &two, KT_PROFILE_TRUECOLOR) == KT_HEX(0x6496c8));
    CHECK(KT_COLOR_KIND(painted(quarter, &two, KT_PROFILE_256)) == KT_KIND_INDEX);
    CHECK(painted(quarter, &two, KT_PROFILE_NONE) == KT_DEFAULT);
    /* Where a colour is the terminal's own: the nearer of the two. */
    quarter = KT_BLEND(KT_TOKEN_ACCENT, KT_TOKEN_SUCCESS, 25); most = KT_BLEND(KT_TOKEN_ACCENT, KT_TOKEN_SUCCESS, 75);
    CHECK(painted(quarter, &kt_theme_terminal, KT_PROFILE_TRUECOLOR) == KT_INDEX(6));
    CHECK(painted(most, &kt_theme_terminal, KT_PROFILE_TRUECOLOR) == KT_INDEX(2));
    CHECK(painted(quarter, &kt_theme_dark, KT_PROFILE_16) == painted(KT_COLOR_ACCENT, &kt_theme_dark, KT_PROFILE_16));

    blank(true);
    kt_text(&canvas, (struct kt_rect){0, 0, 5, 1}, "abcde", KT_BASE);
    kt_gradient(&canvas, (struct kt_rect){0, 0, 5, 1}, KT_TOKEN_ACCENT, KT_TOKEN_INFO);
    CHECK(cell(0, 0)->foreground == KT_BLEND(KT_TOKEN_ACCENT, KT_TOKEN_INFO, 0) && cell(0, 0)->glyph == 'a');
    CHECK(cell(2, 0)->foreground == KT_BLEND(KT_TOKEN_ACCENT, KT_TOKEN_INFO, 50));
    CHECK(cell(4, 0)->foreground == KT_BLEND(KT_TOKEN_ACCENT, KT_TOKEN_INFO, 100) && cell(5, 0)->foreground == KT_COLOR_TEXT);
}

static void shadows(void) {
    blank(true);
    kt_text(&canvas, (struct kt_rect){0, 4, 40, 1}, "0123456789abcdef", KT_BASE);
    kt_shadow(&canvas, (struct kt_rect){2, 1, 10, 3});
    CHECK(cell(12, 4)->attributes == KT_SHADE && cell(13, 2)->attributes == KT_SHADE && cell(4, 4)->attributes == KT_SHADE);
    CHECK(cell(4, 4)->glyph == '4');
    CHECK(!cell(3, 4)->attributes && !cell(12, 1)->attributes && !cell(5, 2)->attributes && !cell(14, 3)->attributes);
    kt_shadow(&canvas, (struct kt_rect){38, 6, 10, 10});   /* off the edge */
}

#define PATH(...) kt_path(&canvas, (const struct kt_point[]){__VA_ARGS__}, \
                          sizeof((const struct kt_point[]){__VA_ARGS__}) / sizeof(struct kt_point), KT_FAINT)

static void paths(void) {
    blank(true);
    /* One parent, two children, drawn as two edges: a tee where they part. */
    PATH({10, 0}, {10, 2}, {4, 2}, {4, 4});
    CHECK(cell(10, 0)->glyph == 0x2502 && cell(10, 2)->glyph == 0x2518 && cell(4, 2)->glyph == 0x250c);
    PATH({10, 0}, {10, 2}, {16, 2}, {16, 4});
    CHECK(cell(10, 1)->glyph == 0x2502 && cell(10, 2)->glyph == 0x2534 && cell(16, 2)->glyph == 0x2510);
    CHECK(cell(7, 2)->glyph == 0x2500 && cell(4, 4)->glyph == 0x2502);
    PATH({20, 0}, {20, 2}, {20, 2}, {20, 4});   /* a corner that is none */
    CHECK(cell(20, 2)->glyph == 0x2502 && cell(20, 4)->glyph == 0x2502);
    PATH({7, 1}, {7, 3});                       /* across another edge */
    CHECK(cell(7, 2)->glyph == 0x253c);
    PATH({13, 5}, {13, 2});                     /* ends on one */
    CHECK(cell(13, 2)->glyph == 0x252c);
    kt_text(&canvas, (struct kt_rect){30, 5, 3, 1}, "abc", KT_BASE);
    PATH({28, 5}, {100, 5});                    /* off the canvas, around text */
    CHECK(cell(31, 5)->glyph == 'b' && cell(29, 5)->glyph == 0x2500 && cell(39, 5)->glyph == 0x2500);
    PATH({0, 6}, {3, 7});                       /* on neither a row nor a column */
    CHECK(cell(0, 6)->glyph == ' ');
    blank(false);
    PATH({2, 0}, {2, 2}, {5, 2});
    CHECK(cell(2, 1)->glyph == '|' && cell(2, 2)->glyph == '+' && cell(4, 2)->glyph == '-');
}

static void cards(void) {
    struct kt_card card = {"*", "implement the parser", "codex", "1m06s", KT_COLOR_SUCCESS, false, false, 0};
    blank(false);
    kt_card_view(&card, &canvas, (struct kt_rect){1, 1, 24, 5});
    CHECK(row_is(1, " | * implement ... 1m06s"));
    CHECK(row_is(2, " |   codex"));
    CHECK(cell(1, 1)->foreground == KT_COLOR_SUCCESS && cell(5, 1)->background == KT_COLOR_RAISED);
    CHECK(cell(5, 3)->background == KT_COLOR_SURFACE);
    card.selected = card.active = true; card.phase = 0.5;
    kt_card_view(&card, &canvas, (struct kt_rect){1, 1, 24, 2});
    CHECK(cell(5, 1)->background == KT_COLOR_SELECTION && cell(5, 1)->foreground == KT_COLOR_ON_SELECTION);
    CHECK(cell(1, 1)->foreground == KT_BLEND(KT_TOKEN_SUCCESS, KT_TOKEN_SURFACE, 60));
    kt_card_view(&card, &canvas, (struct kt_rect){36, 7, 3, 2});   /* too small: nothing */
    CHECK(cell(36, 7)->background == KT_COLOR_SURFACE);
}

/* ---- the clock, in a running program -------------------------------------- */

struct moving { struct kt_motion motion; int ticks; };
static void moving_init(void *model, struct kt_cmds *cmds) { (void)cmds; kt_motion_init(&((struct moving *)model)->motion, 7); }
static bool moving_update(void *model, const struct kt_msg *msg, struct kt_cmds *cmds) {
    struct moving *m = model;
    if (kt_motion_update(&m->motion, msg)) { m->ticks++; return true; }
    if (msg->type != KT_MSG_KEY) return false;
    if (msg->u.event.key == 'w') kt_motion_want(&m->motion, !m->motion.wanted, cmds);
    if (msg->u.event.key == 'e') kt_motion_enable(&m->motion, !m->motion.enabled, cmds);
    return true;
}
static void moving_view(const void *model, struct kt_frame *frame) { (void)model; (void)frame; }

static void clock_runs_only_when_wanted(void) {
    struct moving m;
    struct kt_app app = {moving_init, moving_update, moving_view};
    struct kt_test *t;
    memset(&m, 0, sizeof(m));
    t = kt_test_new(&app, &m, 20, 4, NULL);
    CHECK(t != NULL);
    kt_test_advance(t, 800);
    CHECK(m.ticks == 0 && kt_motion_phase(&m.motion, 400) == 0);
    kt_test_type(t, "w");
    kt_test_advance(t, 240);
    CHECK(m.ticks == 3 && m.motion.elapsed_ms == 240);
    CHECK(kt_motion_phase(&m.motion, 480) == 0.5 && kt_motion_frame(&m.motion, 2, 80) == 1);
    CHECK(kt_motion_phase(&m.motion, 0) == 0 && kt_motion_frame(&m.motion, 0, 80) == 0);
    kt_test_type(t, "e");   /* the user turned motion off */
    kt_test_advance(t, 800);
    CHECK(m.ticks == 3 && !m.motion.timer && kt_motion_phase(&m.motion, 480) == 0);
    kt_test_type(t, "e");
    kt_test_advance(t, 80);
    CHECK(m.ticks == 4);
    kt_test_free(t);
}

int main(void) {
    blends();
    shadows();
    paths();
    cards();
    clock_runs_only_when_wanted();
    puts("effects: blends, shadows, paths, cards and motion passed");
    return 0;
}
