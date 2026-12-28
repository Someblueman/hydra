#include "effects.h"
#include <stdlib.h>

void kt_gradient(struct kt_canvas *c, struct kt_rect r, enum kt_token from, enum kt_token to) {
    int x;
    for (x = 0; x < r.width; x++)
        kt_restyle(c, (struct kt_rect){r.x + x, r.y, 1, r.height},
                   KT_INK(KT_BLEND(from, to, r.width > 1 ? (int)((int64_t)x * 100 / (r.width - 1)) : 0), 0));
}

void kt_shadow(struct kt_canvas *c, struct kt_rect r) {
    static const struct kt_style dark = {KT_KEEP, KT_COLOR_SUNKEN, KT_SHADE};
    if (r.width < 1 || r.height < 1) return;
    kt_restyle(c, (struct kt_rect){r.x + r.width, r.y + 1, 2, r.height}, dark);
    kt_restyle(c, (struct kt_rect){r.x + 2, r.y + r.height, r.width - 2, 1}, dark);
}

/* ---- lines --------------------------------------------------------------- */

enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8 };

/* Indexed by the directions a cell reaches. */
static const uint16_t joined[16] = {
    ' ', 0x2502, 0x2502, 0x2502, 0x2500, 0x2518, 0x2510, 0x2524,
    0x2500, 0x2514, 0x250c, 0x251c, 0x2500, 0x2534, 0x252c, 0x253c};

static unsigned reaches(uint32_t glyph) {
    unsigned i;
    switch (glyph) {
    case '|': case 0x2502: return UP | DOWN;
    case '-': case 0x2500: return LEFT | RIGHT;
    case '+': return UP | DOWN | LEFT | RIGHT;
    default: break;
    }
    for (i = 1; i < 16; i++) if (joined[i] == glyph) return i;
    return 0;
}

static uint32_t ascii_line(unsigned directions) {
    if (!(directions & (unsigned)(LEFT | RIGHT))) return '|';
    return directions & (unsigned)(UP | DOWN) ? '+' : '-';
}

/* Adds directions to a cell. The end of a path (one direction) runs straight
 * on through a blank cell, but only touches a line it finds there. */
static void reach(struct kt_canvas *c, int x, int y, unsigned directions, struct kt_style style) {
    uint32_t there;
    if (x < 0 || y < 0 || x >= c->width || y >= c->height) return;
    there = c->cells[(size_t)y * (size_t)c->stride + (size_t)x].glyph;
    if (!reaches(there) && there != ' ') return;
    if (there == ' ' && !(directions & (unsigned)(LEFT | RIGHT))) directions |= UP | DOWN;
    else if (there == ' ' && !(directions & (unsigned)(UP | DOWN))) directions |= LEFT | RIGHT;
    directions |= reaches(there);
    kt_put(c, x, y, c->unicode ? joined[directions] : ascii_line(directions), style);
}

/* The direction from one point towards another one, or 0 when they are on
 * neither one row nor one column. */
static unsigned towards(struct kt_point a, struct kt_point b) {
    if (a.y == b.y) return a.x < b.x ? RIGHT : a.x > b.x ? LEFT : 0U;
    if (a.x != b.x) return 0U;
    return a.y < b.y ? DOWN : UP;
}

static unsigned opposite(unsigned direction) {
    return direction & (unsigned)(UP | LEFT) ? direction << 1 : direction >> 1;
}

/* The cells between two points, both ends left out. */
static void segment(struct kt_canvas *c, struct kt_point at, struct kt_point to, unsigned on, struct kt_style style) {
    int dx = on == RIGHT ? 1 : on == LEFT ? -1 : 0, dy = on == DOWN ? 1 : on == UP ? -1 : 0;
    int steps = abs(to.x - at.x) + abs(to.y - at.y);
    while (--steps > 0) {
        at.x += dx; at.y += dy;
        reach(c, at.x, at.y, on | opposite(on), style);
    }
}

void kt_path(struct kt_canvas *c, const struct kt_point *points, size_t count, struct kt_style style) {
    unsigned came = 0;
    size_t i;
    for (i = 0; i < count; i++) {
        unsigned on;
        /* A point given twice is one point: straight edges have such corners. */
        if (i + 1 < count && points[i].x == points[i + 1].x && points[i].y == points[i + 1].y) continue;
        on = i + 1 < count ? towards(points[i], points[i + 1]) : 0U;
        if (came || on) reach(c, points[i].x, points[i].y, came | on, style);
        if (!on) return;
        segment(c, points[i], points[i + 1], on, style);
        came = opposite(on);
    }
}

/* ---- cards --------------------------------------------------------------- */

/* An active card's edge brightens and fades with the phase. */
static kt_color edge_tone(const struct kt_card *card) {
    double wave = card->phase < 0.5 ? card->phase * 2 : 2 - card->phase * 2;
    if (!card->active || KT_COLOR_KIND(card->tone) != KT_KIND_TOKEN || !(wave >= 0)) return card->tone;
    return KT_BLEND(KT_COLOR_VALUE(card->tone), KT_TOKEN_SURFACE, (int)(wave * 60));
}

/* One of a card's texts, when it has it. */
static void card_text(struct kt_canvas *c, struct kt_rect row, const char *text, enum kt_align align, struct kt_style style) {
    if (text) (void)kt_text_aligned(c, row, text, align, style);
}

void kt_card_view(const struct kt_card *card, struct kt_canvas *c, struct kt_rect r) {
    kt_color ground = card->selected ? KT_COLOR_SELECTION : KT_COLOR_RAISED;
    kt_color ink = card->selected ? KT_COLOR_ON_SELECTION : KT_COLOR_TEXT;
    kt_color quiet = card->selected ? ink : KT_COLOR_MUTED;
    int y, x = card->glyph ? 4 : 2, note = card->note ? kt_text_width(card->note) + 1 : 0;
    if (r.height > KT_CARD_HEIGHT) r.height = KT_CARD_HEIGHT;
    if (r.width < 4 || r.height < 1) return;
    if (note > r.width / 2) note = 0;
    kt_fill(c, r, KT_STYLE(ink, ground, 0));
    for (y = 0; y < r.height; y++) kt_put(c, r.x, r.y + y, c->unicode ? 0x258cU : '|', KT_INK(edge_tone(card), 0));
    if (card->glyph) kt_text(c, (struct kt_rect){r.x + 2, r.y, 2, 1}, card->glyph, KT_INK(card->tone, 0));
    card_text(c, (struct kt_rect){r.x + x, r.y, r.width - x - 1 - note, 1}, card->title, KT_ALIGN_LEFT, KT_INK(ink, KT_BOLD));
    if (note) card_text(c, (struct kt_rect){r.x + r.width - note, r.y, note - 1, 1}, card->note, KT_ALIGN_RIGHT, KT_INK(quiet, 0));
    if (r.height > 1) card_text(c, (struct kt_rect){r.x + x, r.y + 1, r.width - x - 1, 1}, card->detail, KT_ALIGN_LEFT, KT_INK(quiet, 0));
}
