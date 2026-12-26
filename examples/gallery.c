/* gallery: what the library can draw, on three pages.
 *
 *   Graph   a build that runs: node cards joined by lines, moving on one
 *           shared clock that stops when nothing works or motion is off
 *   Text    Markdown, coloured source, and a text box that wraps
 *   Colour  every theme token, blends between them, surfaces, a shadow
 *
 *   gallery           interactive; the keys are in the footer
 *   gallery --print   each page once, as plain lines */
#include "components.h"
#include "effects.h"
#include "markdown.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { GRAPH, TEXT, COLOUR, PAGES };
enum { CLOCK = 1 };
enum { STEP_MS = 1600 };

struct node { const char *name, *agent; int column, row, needs[2]; };
/* A diamond with a tail; `needs` are indexes, -1 for none. */
static const struct node nodes[] = {
    {"design the interface", "claude", 1, 0, {-1, -1}}, {"write the parser", "codex", 0, 1, {0, -1}},
    {"write the printer", "claude", 1, 1, {0, -1}},     {"update the guide", "opencode", 2, 1, {0, -1}},
    {"join and test", "codex", 1, 2, {1, 2}},           {"review", "claude", 1, 3, {4, 3}}};
#define NODES ((int)(sizeof(nodes) / sizeof(nodes[0])))

static const char markdown[] =
    "## What changed\n"
    "The parser reads **one line at a time** and keeps *nothing* between calls, so `kt_markdown` can draw text "
    "that is still arriving.\n\n"
    "- Lists, quotes and headings wrap to the width\n"
    "- A link shows its address: [guide](https://example.invalid)\n"
    "  1. and lists nest\n\n"
    "> Nothing is hidden that a reader should see.\n\n"
    "```c\n"
    "/* Two tokens, mixed when painted. */\n"
    "kt_color edge = KT_BLEND(from, to, 40);\n"
    "if (!ready) return \"not yet\";   // 24-bit or 256\n"
    "```\n";

struct model {
    int page, selected, theme;
    bool dialog;
    struct kt_motion motion;
    struct kt_textarea note;
    char text[512];
};

static const struct kt_theme *const themes[] = {&kt_theme_dark, &kt_theme_light, &kt_theme_terminal};

/* ---- the pretend build ---------------------------------------------------- */

/* Which row of the graph is working now; past the last one the build is done
 * for a while, then it starts again. */
static int working_row(const struct model *m) { return (int)(m->motion.elapsed_ms / STEP_MS % 6); }

static struct kt_card card_of(const struct model *m, int i) {
    static const char *const spin[] = {"\xe2\xa0\x8b", "\xe2\xa0\x99", "\xe2\xa0\xb9", "\xe2\xa0\xb8", "\xe2\xa0\xbc",
                                       "\xe2\xa0\xb4", "\xe2\xa0\xa6", "\xe2\xa0\xa7", "\xe2\xa0\x87", "\xe2\xa0\x8f"};
    int now = working_row(m);
    struct kt_card card = {"\xe2\x97\x8b", nodes[i].name, nodes[i].agent, NULL, KT_COLOR_FAINT, m->selected == i, false, 0};
    if (nodes[i].row < now) { card.glyph = "\xe2\x9c\x93"; card.tone = KT_COLOR_SUCCESS; card.note = "done"; }
    if (nodes[i].row != now) return card;
    card.glyph = spin[kt_motion_frame(&m->motion, 10, 80)];
    card.tone = KT_COLOR_ACCENT;
    card.active = true;
    card.phase = kt_motion_phase(&m->motion, STEP_MS / 2);
    return card;
}

static struct kt_rect card_place(struct kt_rect area, int i) {
    int width = (area.width - 4) / 3;
    if (width > 30) width = 30;
    return (struct kt_rect){area.x + (area.width - 3 * width - 4) / 2 + nodes[i].column * (width + 2),
                            area.y + nodes[i].row * 5, width, KT_CARD_HEIGHT};
}

static void draw_edge(const struct model *m, struct kt_canvas *canvas, struct kt_rect area, int from, int to) {
    struct kt_rect a = card_place(area, from), b = card_place(area, to);
    int ax = a.x + a.width / 2, bx = b.x + b.width / 2, below = a.y + KT_CARD_HEIGHT, turn = b.y - 2;
    struct kt_point points[] = {{ax, below}, {ax, turn}, {bx, turn}, {bx, b.y - 1}};
    bool lit = nodes[from].row < working_row(m);
    kt_path(canvas, points, 4, KT_INK(lit ? KT_COLOR_SUCCESS : KT_COLOR_FAINT, 0));
}

static void draw_graph(const struct model *m, struct kt_canvas *canvas, struct kt_rect area) {
    int i, n;
    for (n = 0; n < 2; n++) for (i = 0; i < NODES; i++)
        if (nodes[i].needs[n] >= 0) draw_edge(m, canvas, area, nodes[i].needs[n], i);
    for (i = 0; i < NODES; i++) {
        struct kt_card card = card_of(m, i);
        kt_card_view(&card, canvas, card_place(area, i));
    }
}

/* ---- the other pages ------------------------------------------------------ */

static struct kt_rect note_place(struct kt_rect area) {
    struct kt_rect rest;
    return kt_rect_inset(kt_rect_cut(area, KT_SIDE_BOTTOM, 5, &rest), 1, 0, 0, 0);
}

static void draw_text(const struct model *m, struct kt_canvas *canvas, struct kt_rect area) {
    struct kt_rect page = area;
    page.height -= 6;
    (void)kt_markdown(canvas, page, markdown, 0);
    kt_rule(canvas, (struct kt_rect){area.x, area.y + area.height - 5, area.width, 1}, "A note", KT_INK(KT_COLOR_MUTED, 0));
    kt_textarea_view(&m->note, canvas, note_place(area));
}

static void draw_swatches(struct kt_canvas *canvas, struct kt_rect area) {
    static const struct { enum kt_token token; const char *name; } inks[] = {
        {KT_TOKEN_TEXT, "text"}, {KT_TOKEN_MUTED, "muted"}, {KT_TOKEN_FAINT, "faint"}, {KT_TOKEN_ACCENT, "accent"},
        {KT_TOKEN_SUCCESS, "success"}, {KT_TOKEN_WARNING, "warning"}, {KT_TOKEN_DANGER, "danger"}, {KT_TOKEN_INFO, "info"}};
    int i;
    for (i = 0; i < 8; i++) {
        struct kt_rect at = {area.x + i % 4 * (area.width / 4), area.y + i / 4, area.width / 4, 1};
        kt_text(canvas, at, canvas->unicode ? "\xe2\x96\x88\xe2\x96\x88" : "##", KT_INK(KT_TOKEN(inks[i].token), 0));
        kt_text(canvas, kt_rect_inset(at, 0, 0, 0, 3), inks[i].name, KT_INK(KT_TOKEN(inks[i].token), 0));
    }
}

static void draw_colour(struct kt_canvas *canvas, struct kt_rect area) {
    static const enum kt_token ends[][2] = {{KT_TOKEN_ACCENT, KT_TOKEN_INFO}, {KT_TOKEN_SUCCESS, KT_TOKEN_WARNING},
                                            {KT_TOKEN_WARNING, KT_TOKEN_DANGER}};
    static const struct { kt_color ground; const char *name; } grounds[] = {
        {KT_COLOR_SUNKEN, "sunken"}, {KT_COLOR_SURFACE, "surface"}, {KT_COLOR_RAISED, "raised"}, {KT_COLOR_SELECTION, "selection"}};
    int i, x, wide = area.width / 4;
    draw_swatches(canvas, area);
    for (i = 0; i < 3; i++) {
        struct kt_rect bar = {area.x, area.y + 3 + i, area.width, 1};
        for (x = 0; x < bar.width; x++) kt_put(canvas, bar.x + x, bar.y, canvas->unicode ? 0x2584U : '#', KT_INK(KT_COLOR_TEXT, 0));
        kt_gradient(canvas, bar, ends[i][0], ends[i][1]);
    }
    for (i = 0; i < 4; i++) {
        struct kt_rect panel = {area.x + i * wide, area.y + 8, wide - 3, 3};
        kt_shadow(canvas, panel);
        kt_fill(canvas, panel, KT_STYLE(KT_COLOR_TEXT, grounds[i].ground, 0));
        kt_text(canvas, kt_rect_pad(panel, 2, 1), grounds[i].name, KT_INK(KT_KEEP, 0));
    }
}

static void draw_dialog(struct kt_canvas *canvas) {
    struct kt_rect all = {0, 0, canvas->width, canvas->height}, box = kt_rect_center(all, 48, 7);
    kt_restyle(canvas, all, KT_STYLE(KT_KEEP, KT_KEEP, KT_SHADE));
    kt_shadow(canvas, box);
    kt_fill(canvas, box, KT_STYLE(KT_COLOR_TEXT, KT_COLOR_RAISED, 0));
    kt_box(canvas, box, &kt_border_rounded, KT_INK(KT_COLOR_ACCENT, 0));
    kt_box_title(canvas, box, "In front", KT_ALIGN_LEFT, KT_INK(KT_COLOR_TEXT, KT_BOLD));
    (void)kt_paragraph(canvas, kt_rect_pad(box, 3, 2), "The page behind keeps its colours and moves on, but no longer competes. d closes this.",
                       KT_INK(KT_COLOR_TEXT, 0));
}

/* ---- the application ------------------------------------------------------- */

static struct kt_rect body(int columns, int rows) { return (struct kt_rect){3, 2, columns - 6, rows - 4}; }

static void draw(const struct model *m, struct kt_canvas *canvas) {
    static const char *const names[] = {"Graph", "Text", "Colour"};
    struct kt_rect area = body(canvas->width, canvas->height);
    int i, x = 11;
    kt_clear(canvas, KT_BASE);
    kt_fill(canvas, (struct kt_rect){0, 0, canvas->width, 1}, KT_STYLE(KT_COLOR_TEXT, KT_COLOR_SUNKEN, 0));
    kt_text(canvas, (struct kt_rect){2, 0, 8, 1}, "gallery", KT_INK(KT_COLOR_TEXT, KT_BOLD));
    kt_gradient(canvas, (struct kt_rect){2, 0, 7, 1}, KT_TOKEN_ACCENT, KT_TOKEN_INFO);
    for (i = 0; i < PAGES; i++) {
        int width = kt_text_width(names[i]) + 2;
        struct kt_style style = i == m->page ? KT_STYLE(KT_COLOR_ON_SELECTION, KT_COLOR_SELECTION, KT_BOLD) : KT_INK(KT_COLOR_MUTED, 0);
        if (i == m->page) kt_fill(canvas, (struct kt_rect){x, 0, width, 1}, style);
        kt_text(canvas, (struct kt_rect){x + 1, 0, width - 1, 1}, names[i], style);
        x += width + 1;
    }
    if (m->page == GRAPH) draw_graph(m, canvas, area);
    else if (m->page == TEXT) draw_text(m, canvas, area);
    else draw_colour(canvas, area);
    kt_fill(canvas, (struct kt_rect){0, canvas->height - 1, canvas->width, 1}, KT_STYLE(KT_COLOR_MUTED, KT_COLOR_SUNKEN, 0));
    (void)kt_text_aligned(canvas, (struct kt_rect){2, canvas->height - 1, canvas->width - 4, 1},
                          m->note.focused ? "type a note   esc stops typing" :
                          "tab page   j/k step   e edit the note   d dialog   m motion   t theme   q quit", KT_ALIGN_LEFT, KT_INK(KT_KEEP, 0));
    if (m->dialog) draw_dialog(canvas);
}

static void model_init(struct model *m) {
    memset(m, 0, sizeof(*m));
    kt_motion_init(&m->motion, CLOCK);
    kt_textarea_init(&m->note, m->text, sizeof(m->text));
    m->note.placeholder = "Press e and write; ctrl+j starts a new line";
}

static void init(void *model, struct kt_cmds *cmds) { kt_motion_want(&((struct model *)model)->motion, true, cmds); }

/* Keys while typing go to the note; Enter and Esc both leave it. */
static bool typing(struct model *m, const struct kt_msg *msg, struct kt_cmds *cmds) {
    enum kt_textarea_result result = kt_textarea_update(&m->note, msg, cmds);
    if (result == KT_TEXTAREA_SUBMITTED) m->note.focused = false;
    if (result != KT_TEXTAREA_IGNORED) return true;
    if (msg->type != KT_MSG_KEY || msg->u.event.key != KT_KEY_ESCAPE) return false;
    m->note.focused = false;
    return true;
}

static bool command(struct model *m, uint32_t key, struct kt_cmds *cmds) {
    switch (key) {
    case KT_KEY_TAB: m->page = (m->page + 1) % PAGES; return true;
    case 'j': m->selected = (m->selected + 1) % NODES; return true;
    case 'k': m->selected = (m->selected + NODES - 1) % NODES; return true;
    case 'e': m->page = TEXT; m->note.focused = true; return true;
    case 'd': m->dialog = !m->dialog; return true;
    case 'm': kt_motion_enable(&m->motion, !m->motion.enabled, cmds); return true;
    case 't': m->theme = (m->theme + 1) % 3; kt_cmd_theme(cmds, themes[m->theme]); return true;
    case 'q': kt_cmd_quit(cmds, 0); return true;
    default: return false;
    }
}

static bool update(void *model, const struct kt_msg *msg, struct kt_cmds *cmds) {
    struct model *m = model;
    if (kt_motion_update(&m->motion, msg)) return true;
    if (msg->type == KT_MSG_RESIZE) kt_textarea_place(&m->note, note_place(body(msg->u.resize.columns, msg->u.resize.rows)));
    if (m->note.focused) return typing(m, msg, cmds);
    return msg->type == KT_MSG_KEY && command(m, msg->u.event.key, cmds);
}

static void view(const void *model, struct kt_frame *frame) { draw(model, kt_frame_canvas(frame)); }

static const struct kt_app gallery_app = {init, update, view};

static const char *variable(void *context, const char *name) { (void)context; return getenv(name); }

static int print(void) {
    static struct kt_cell cells[100 * 28];
    static struct model model;
    struct kt_canvas canvas;
    struct kt_paint paint = {&kt_theme_dark, kt_profile_detect(variable, NULL, isatty(STDOUT_FILENO) != 0)};
    int row;
    model_init(&model);
    model.motion.elapsed_ms = STEP_MS;
    for (model.page = 0; model.page < PAGES; model.page++) {
        if (!kt_init(&canvas, cells, sizeof(cells) / sizeof(cells[0]), 100, 28, true)) return 1;
        draw(&model, &canvas);
        for (row = 0; row < canvas.height; row++)
            if (!kt_write_row(&canvas, row, stdout, &paint) || putchar('\n') == EOF) return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    static struct model model;
    struct kt_options options = {0};
    struct kt_program *program;
    int status;
    if (argc > 1 && !strcmp(argv[1], "--print")) return print();
    model_init(&model);
    options.alt_screen = true;
    options.bracketed_paste = true;
    options.theme = themes[0];
    program = kt_program_new(&gallery_app, &model, &options);
    if (!program) return 1;
    status = kt_program_run(program);
    kt_program_free(program);
    if (status < 0) fputs("gallery needs an interactive terminal; try --print\n", stderr);
    return status < 0 ? 1 : status;
}
