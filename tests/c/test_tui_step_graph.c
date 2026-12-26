#include "../../src/tui/step_graph.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The step graph (src/tui/step_graph.c) from steps to the drawn lines. A
 * drawing is compared whole, so a line that suggests a need that is not
 * there fails as a missing one does. */
static int failures;
static void check(bool ok, const char *name) {
    printf("%s - %s\n", ok ? "ok" : "not ok", name);
    if (!ok) failures++;
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
static struct step_graph graph;
static struct step_graph_layout layout;
/* 0: a line a step; else the width of a step's card. */
static int cards;
static bool placed(int width) {
    return cards ? step_graph_place_cards(&graph, width, 200, cards, &layout) : step_graph_place(&graph, width, &layout);
}

/* The rows as text without trailing blanks. */
/* One canvas row as text without trailing blanks, at out + used; the new length. */
static size_t draw_row(const struct kt_canvas *c, int y, int width, char *out, size_t used, size_t size) {
    size_t end = used;
    int x;
    for (x = 0; x < width && used + 8U < size; x++) {
        const struct kt_cell *cell = &c->cells[y * c->stride + x];
        used += kt_utf8_encode(cell->glyph ? cell->glyph : ' ', out + used);
        if (out[used - 1U] != ' ') end = used;
    }
    out[end] = '\n';
    return end + 1U;
}

static void draw(const struct step_graph_item *items, size_t count, int width, bool unicode, size_t selected, char *out, size_t size) {
    static struct kt_cell cells[200 * 64];
    struct step_graph_look looks[STEP_GRAPH_STEPS];
    struct kt_canvas c;
    size_t i, used = 0;
    int y;
    out[0] = '\0';
    if (!step_graph_build(&graph, items, count)) { snprintf(out, size, "no graph"); return; }
    if (!placed(width)) { snprintf(out, size, "no room"); return; }
    for (i = 0; i < graph.count; i++) looks[i] = (struct step_graph_look){"o", KT_BASE, KT_BASE, "agent", false, 0};
    if (!kt_init(&c, cells, COUNT(cells), width, layout.height, unicode)) return;
    kt_clear(&c, KT_BASE);
    step_graph_draw(&c, 0, 0, &graph, &layout, looks, selected);
    for (y = 0; y < layout.height; y++) used = draw_row(&c, y, width, out, used, size);
    out[used] = '\0';
}

static void drawn(const char *name, const struct step_graph_item *items, size_t count, int width, bool unicode, size_t selected, const char *expected) {
    char text[8192];
    draw(items, count, width, unicode, selected, text, sizeof(text));
    if (strcmp(text, expected)) printf("# drawn:\n%s# expected:\n%s", text, expected);
    check(!strcmp(text, expected), name);
}

static const struct step_graph_item fork[] = {{"flag", "-", false}, {"list", "-", false}, {"docs", "-", false},
    {"join", "flag,list,docs", false}, {"check", "join", false}};
static const struct step_graph_item uneven[] = {{"schema", "", false}, {"api", "schema", false}, {"page", "schema", false},
    {"docs", "api", false}, {"join", "docs,page", false}, {"check", "join", false}};
static const struct step_graph_item crossed[] = {{"a", "-", false}, {"b", "-", false}, {"c", "-", false}, {"x", "a,b", false}, {"y", "b,c", false}, {"z", "a,c", false}};

static void drawing_cases(void) {
    static const struct step_graph_item chain[] = {{"implement", "-", false}, {"check", "implement", false}, {"publish", "check", false}};
    static const struct step_graph_item apart[] = {{"one", "-", false}, {"two", "-", false}};
    drawn("steps that can run together share a row above the one that joins them", fork, COUNT(fork), 43, false, SIZE_MAX,
          " o flag   o list   o docs\n +--------+--------+\n          o join\n          |\n          o check\n");
    drawn("the selected step is bracketed", fork, COUNT(fork), 43, false, 1,
          " o flag  [o list]  o docs\n +--------+--------+\n          o join\n          |\n          o check\n");
    drawn("a need from further up runs past the rows between", uneven, COUNT(uneven), 43, false, SIZE_MAX,
          "      o schema\n +----+---+\n o api    o page\n |        |\n o docs   |\n +---+----+\n     o join\n     |\n     o check\n");
    drawn("steps one after another read as a sentence", chain, COUNT(chain), 60, false, SIZE_MAX, " o implement > o check > o publish\n");
    drawn("a long sentence wraps", chain, COUNT(chain), 30, false, SIZE_MAX, " o implement > o check\n  > o publish\n");
    drawn("steps without needs stand side by side without lines", apart, COUNT(apart), 43, false, SIZE_MAX, " o one  o two\n");
    cards = 14;
    drawn("cards stand over the middle of what joins them", fork, COUNT(fork), 50, false, 1,
          "| o flag         | o list         | o docs\n|   agent        |   agent        |   agent\n       +----------------+----------------+\n"
          "                        |\n                 | o join\n                 |   agent\n                        |\n                        |\n"
          "                 | o check\n                 |   agent\n");
    cards = 0;
    drawn("box lines on a UTF-8 terminal", fork, COUNT(fork), 43, true, SIZE_MAX,
          " o flag   o list   o docs\n \xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\xbc"
          "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x98\n          o join\n          \xe2\x94\x82\n          o check\n");
}

/* Follows the lines of the drawing from under each step and compares the
 * steps they arrive at with its needs: what a reader would conclude. */
enum { NORTH = 1, SOUTH = 2, WEST = 4, EAST = 8 };
static unsigned arms(uint32_t glyph) {
    switch (glyph) {
    case 0x2502: return NORTH | SOUTH;
    case 0x2500: return WEST | EAST;
    case 0x2518: return NORTH | WEST;
    case 0x2510: return SOUTH | WEST;
    case 0x2514: return NORTH | EAST;
    case 0x250c: return SOUTH | EAST;
    case 0x2524: return NORTH | SOUTH | WEST;
    case 0x251c: return NORTH | SOUTH | EAST;
    case 0x2534: return NORTH | WEST | EAST;
    case 0x252c: return SOUTH | WEST | EAST;
    case 0x253c: return NORTH | SOUTH | WEST | EAST;
    default: return 0;
    }
}

static size_t step_at(int x, int y) {
    size_t i;
    for (i = 0; i < layout.slot_count; i++) {
        const struct step_graph_slot *s = &layout.slots[i];
        int left = s->x + (cards ? -s->lead : 1), right = s->x + (cards ? 0 : 1) + s->width;
        if (!s->via && y >= s->y && y < s->y + (cards ? 2 : 1) && x >= left && x < right) return s->step;
    }
    return SIZE_MAX;
}

/* Marks the steps reached going down (or sideways) from (x, y). A line that
 * meets an upright one goes on behind it: that is how two lines cross. */
static void follow(const struct kt_canvas *c, int x, int y, unsigned from, bool *seen, bool *reached) {
    unsigned way;
    size_t step;
    if (x < 0 || y < 0 || x >= c->width || y >= c->height) return;
    step = step_at(x, y);
    if (step != SIZE_MAX) { if (from == NORTH) reached[step] = true; return; }
    way = arms(c->cells[y * c->stride + x].glyph);
    if (way == (NORTH | SOUTH) && (from & (WEST | EAST))) way = WEST | EAST;
    if (!(way & from) || seen[(y * c->width + x) * 16 + (int)from]) return;
    seen[(y * c->width + x) * 16 + (int)from] = true;
    if ((way & SOUTH) && from != SOUTH) follow(c, x, y + 1, NORTH, seen, reached);
    if ((way & WEST) && from != WEST) follow(c, x - 1, y, EAST, seen, reached);
    if ((way & EAST) && from != EAST) follow(c, x + 1, y, WEST, seen, reached);
}

/* Where the lines of a step start: under its mark, or the middle of its card. */
static void follow_from(const struct kt_canvas *c, const struct step_graph_slot *s, bool *seen, bool *reached) {
    if (cards) follow(c, s->x, s->y + 2, NORTH, seen, reached);
    else follow(c, s->x + 1, s->y + 1, NORTH, seen, reached);
}

static bool lines_say(const struct step_graph_item *items, size_t count, int width, size_t *refused) {
    static struct kt_cell cells[200 * 200];
    static bool seen[200 * 200 * 16];
    struct step_graph_look looks[STEP_GRAPH_STEPS];
    struct kt_canvas c;
    size_t i, k;
    if (!step_graph_build(&graph, items, count)) return false;
    if (!placed(width)) { ++*refused; return true; }
    if (layout.chain) return true;
    for (i = 0; i < graph.count; i++) looks[i] = (struct step_graph_look){"o", KT_BASE, KT_BASE, "agent", false, 0};
    if (!kt_init(&c, cells, COUNT(cells), width, layout.height, true)) return false;
    kt_clear(&c, KT_BASE);
    step_graph_draw(&c, 0, 0, &graph, &layout, looks, SIZE_MAX);
    for (i = 0; i < layout.slot_count; i++) {
        const struct step_graph_slot *s = &layout.slots[i];
        bool reached[STEP_GRAPH_STEPS] = {false};
        if (s->via) continue;
        memset(seen, 0, sizeof(seen));
        follow_from(&c, s, seen, reached);
        for (k = 0; k < graph.count; k++) if (reached[k] != graph.needs[k][s->step]) return false;
    }
    return true;
}

/* Step at of a made-up plan: it needs about a third of the steps before it. */
static struct step_graph_item random_step(size_t at, unsigned long *seed) {
    static char ids[12][32], needs[12][400];
    size_t j, used = 0;
    snprintf(ids[at], sizeof(ids[at]), "step%zu", at);
    needs[at][0] = '\0';
    for (j = 0; j < at; j++) {
        *seed = (*seed * 1103515245UL + 12345UL) & 0x7fffffffUL;
        if (!((*seed >> 16) % 3UL)) used += (size_t)snprintf(needs[at] + used, sizeof(needs[at]) - used, "%s%s", used ? "," : "", ids[j]);
    }
    return (struct step_graph_item){ids[at], needs[at], false};
}

/* Many small graphs from a fixed sequence. A drawing in a narrow pane may be
 * refused, never wrong. */
static void many_graphs(int width, size_t most_refused, const char *name) {
    struct step_graph_item items[12];
    unsigned long seed = 12345UL;
    size_t round, i, wrong = 0, refused = 0;
    for (round = 0; round < 1500U; round++) {
        size_t count = 4U + round % 7U;
        for (i = 0; i < count; i++) items[i] = random_step(i, &seed);
        if (!lines_say(items, count, width, &refused) && !wrong++) for (i = 0; i < count; i++) printf("# %s needs %s\n", items[i].id, items[i].needs);
    }
    if (wrong || refused > most_refused) printf("# of 1500 graphs %zu drawn wrong, %zu refused\n", wrong, refused);
    check(!wrong && refused <= most_refused, name);
}

static void line_cases(void) {
    size_t refused = 0;
    check(lines_say(crossed, COUNT(crossed), 80, &refused) && !refused, "lines that cross do not join");
    many_graphs(120, 0, "the lines of every drawing lead to exactly the steps that need each step");
    many_graphs(43, 0, "and so they do in a narrow side pane");
    cards = 16;
    many_graphs(180, 60, "and between cards");
    many_graphs(64, 1500, "and between cards cut to a narrower pane");
    cards = 0;
}

static void model_cases(void) {
    static const struct step_graph_item folded[] = {{"make-a", "-", true}, {"a", "make-a", false}, {"make-b", "a", true}, {"b", "make-b,make-a", false}};
    static const struct step_graph_item missing[] = {{"a", "gone", false}};
    static const struct step_graph_item cycle[] = {{"a", "b", false}, {"b", "a", false}};
    static const struct step_graph_item shortcut[] = {{"a", "-", false}, {"b", "a", false}, {"c", "a,b", false}};
    struct step_graph_item wide[30];
    char ids[30][16], text[64];
    size_t i;
    check(step_graph_build(&graph, folded, COUNT(folded)) && graph.count == 2U && graph.needs[1][0] && step_graph_position(&graph, 0) == SIZE_MAX &&
          step_graph_position(&graph, 3) == 1U, "a folded step hands its needs to the steps that need it");
    check(!step_graph_build(&graph, missing, 1) && !step_graph_build(&graph, cycle, 2) && !step_graph_build(&graph, cycle, 0),
          "an unknown need, a cycle and no steps are refused");
    check(step_graph_build(&graph, shortcut, 3) && graph.needs[2][1] && !graph.needs[2][0] && graph.after[2][0], "a need another need implies is not drawn twice");
    check(step_graph_build(&graph, fork, COUNT(fork)) && graph.widest == 3U && graph.levels == 3U, "the graph knows how many steps can run together");
    step_graph_names(&graph, 3, false, text, sizeof(text));
    check(!strcmp(text, "flag, list and docs"), "needs are named in words");
    step_graph_names(&graph, 0, true, text, sizeof(text));
    check(!strcmp(text, "join"), "so is what needs a step");
    step_graph_names(&graph, 3, false, text, 30);
    check(!strcmp(text, "flag and 2 more"), "names that do not fit are counted");
    for (i = 0; i < 30U; i++) { snprintf(ids[i], sizeof(ids[i]), "component-%zu", i); wide[i] = (struct step_graph_item){ids[i], "-", false}; }
    check(step_graph_build(&graph, wide, 12) && step_graph_place(&graph, 43, &layout) && layout.height == 1, "a wide row keeps every step as a mark");
    check(step_graph_build(&graph, wide, 30) && !step_graph_place(&graph, 43, &layout), "a row that cannot fit is refused, not cut");
}

static void result_cases(void) {
    const struct step_graph_work joined[] = {{"b-flag", false}, {"b-list", false}, {"b-docs", false}, {"b-join", false}, {"b-join", true}};
    const struct step_graph_work unchecked[] = {{"b-flag", false}, {"b-list", false}, {"b-docs", false}, {"b-join", false}, {NULL, false}};
    static const struct step_graph_item split[] = {{"one", "-", false}, {"two", "-", false}, {"check", "one,two", false}};
    const struct step_graph_work apart[] = {{"b-one", false}, {"b-two", false}, {"b-two", true}};
    check(step_graph_build(&graph, fork, COUNT(fork)) && step_graph_result(&graph, joined) == 3U, "the result is on the branch the check looked at");
    check(step_graph_result(&graph, unchecked) == 3U, "without a check it is on the last branch worked on");
    check(step_graph_build(&graph, split, COUNT(split)) && step_graph_result(&graph, apart) == SIZE_MAX, "no single branch holds the result of two");
}

int main(void) {
    model_cases();
    drawing_cases();
    line_cases();
    result_cases();
    return failures ? 1 : 0;
}
