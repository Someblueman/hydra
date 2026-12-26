#ifndef HYDRA_TUI_STEP_GRAPH_H
#define HYDRA_TUI_STEP_GRAPH_H
#include "kettle/kettle.h"
#include <stdbool.h>
#include <stddef.h>

/* The dependency graph of a plan or a run, small enough to stay whole on a
 * page: one line per step, steps that can run side by side on one row, and
 * lines down to what depends on them. Knows nothing of plans or runs; the
 * caller gives steps and gets back an order, a layout and the drawing. */
#define STEP_GRAPH_STEPS 128
#define STEP_GRAPH_SLOTS 512
#define STEP_GRAPH_PORTS 1024

/* needs is a comma list of ids, "-" or "" for none. A folded step (one that
 * only creates the branch another step works on) is left out; the steps that
 * need it take over its needs. */
struct step_graph_item { const char *id, *needs; bool fold; };

/* The steps in reading order (level by level), each with the direct needs
 * that are not implied by another need, and everything it depends on. */
struct step_graph {
    size_t count, levels, widest;
    size_t item[STEP_GRAPH_STEPS];              /* the caller's index */
    const char *id[STEP_GRAPH_STEPS];
    size_t level[STEP_GRAPH_STEPS];
    bool needs[STEP_GRAPH_STEPS][STEP_GRAPH_STEPS], after[STEP_GRAPH_STEPS][STEP_GRAPH_STEPS];
};

/* False when a need names no step, the steps form a cycle or there are none. */
bool step_graph_build(struct step_graph *g, const struct step_graph_item *items, size_t count);
/* The position of the caller's step in reading order; SIZE_MAX when folded. */
size_t step_graph_position(const struct step_graph *g, size_t item);
/* "flag, list and docs": what step at needs (or, with needed_by, what needs
 * it) directly. Empty when nothing. Names that do not fit are counted. */
void step_graph_names(const struct step_graph *g, size_t at, bool needed_by, char *out, size_t size);
/* Appends name to a list of total names: ", " or " and " before it. */
void step_graph_name(char *out, size_t size, const char *name, size_t index, size_t total);

/* What a step does for the result: the branch it works on ("" when the plan
 * does not say, NULL when it does no work), and whether it checks the work. */
struct step_graph_work { const char *branch; bool check; };
/* The step whose branch holds the result: the one the checks look at, or
 * without checks the last one. SIZE_MAX when that is not one branch. */
size_t step_graph_result(const struct step_graph *g, const struct step_graph_work *work);

/* A place on a level: a step, or a line that passes the level on its way
 * from a step to one further down. */
/* x is the column its lines use: the mark, or the middle of a card, which
 * reaches lead columns to the left of it. */
struct step_graph_slot { size_t step, level, group; int x, y, width, lead; bool via; };
/* Lines between two levels that share a row: every slot of the group leads
 * to the same slots below. track is -1 for one straight line down. */
struct step_graph_group { size_t level; int track, left, right; };
struct step_graph_port { size_t group, slot; int x; };
struct step_graph_layout {
    bool chain;                                 /* one after another: drawn as a sentence */
    bool cards;
    int height;
    size_t slot_count, group_count, port_count, first[STEP_GRAPH_STEPS + 1];
    int row[STEP_GRAPH_STEPS + 1];              /* the row of each level */
    struct step_graph_slot slots[STEP_GRAPH_SLOTS];
    struct step_graph_group groups[STEP_GRAPH_SLOTS];
    struct step_graph_port ports[STEP_GRAPH_PORTS];
};
/* Lays the graph out in width columns, cutting long names where a row needs
 * it. False when even bare marks do not fit side by side, or when lines
 * would have to share a column and show a need that is not there. */
bool step_graph_place(const struct step_graph *g, int width, struct step_graph_layout *l);

/* The same graph with a card of card_width columns (less where a row needs
 * it) and KT_CARD_HEIGHT rows for each step. False also when the cards would
 * be too narrow to read or take more than height rows. */
bool step_graph_place_cards(const struct step_graph *g, int width, int height, int card_width, struct step_graph_layout *l);

/* The state mark of a step, the style of the mark and the name, and what a
 * card says under the name (NULL for nothing). */
struct step_graph_look { const char *mark; struct kt_style mark_style, style; const char *detail; bool active; double phase; };
/* Draws at (x, y), which may lie above the canvas when scrolled. selected
 * (SIZE_MAX for none) is bracketed, and all it depends on and all that waits
 * for it is lit. looks are in reading order. */
void step_graph_draw(struct kt_canvas *c, int x, int y, const struct step_graph *g, const struct step_graph_layout *l,
                     const struct step_graph_look *looks, size_t selected);
#endif
