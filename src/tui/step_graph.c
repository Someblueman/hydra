#include "step_graph.h"
#include "kettle/effects.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- the graph ------------------------------------------------------------ */

static size_t named_item(const struct step_graph_item *items, size_t count, const char *name, size_t length) {
    size_t i;
    for (i = 0; i < count; i++) if (strlen(items[i].id) == length && !memcmp(items[i].id, name, length)) return i;
    return SIZE_MAX;
}

/* Declared needs, one row per item, in the caller's numbering. */
static bool read_needs(const struct step_graph_item *items, size_t count, bool (*needs)[STEP_GRAPH_STEPS]) {
    size_t i;
    for (i = 0; i < count; i++) {
        const char *at = items[i].needs;
        if (!at || !*at || !strcmp(at, "-")) continue;
        for (;;) {
            size_t length = strcspn(at, ","), need = named_item(items, count, at, length);
            if (need == SIZE_MAX) return false;
            needs[i][need] = true;
            if (!at[length]) break;
            at += length + 1U;
        }
    }
    return true;
}

/* Everything each item depends on. False when an item depends on itself. */
static bool close_needs(bool (*after)[STEP_GRAPH_STEPS], size_t count) {
    size_t i, j, k;
    for (k = 0; k < count; k++)
        for (i = 0; i < count; i++)
            if (after[i][k]) for (j = 0; j < count; j++) after[i][j] = after[i][j] || after[k][j];
    for (i = 0; i < count; i++) if (after[i][i]) return false;
    return true;
}

/* The longest way down to item through the items that are shown. */
static size_t item_level(const struct step_graph_item *items, size_t count, bool (*after)[STEP_GRAPH_STEPS],
                         const size_t *known, const bool *done, size_t item) {
    size_t i, level = 0;
    for (i = 0; i < count; i++) {
        if (!after[item][i] || items[i].fold) continue;
        if (!done[i]) return SIZE_MAX;
        if (known[i] + 1U > level) level = known[i] + 1U;
    }
    return level;
}

static void order_items(struct step_graph *g, const struct step_graph_item *items, size_t count) {
    size_t known[STEP_GRAPH_STEPS], shown = 0, i, level;
    bool done[STEP_GRAPH_STEPS] = {false};
    for (i = 0; i < count; i++) if (!items[i].fold) shown++;
    for (level = 0; g->count < shown; level++) {
        size_t start = g->count;
        for (i = 0; i < count; i++) {
            if (items[i].fold || done[i] || item_level(items, count, g->after, known, done, i) != level) continue;
            g->item[g->count] = i; g->id[g->count] = items[i].id; g->level[g->count++] = level;
        }
        for (i = start; i < g->count; i++) { done[g->item[i]] = true; known[g->item[i]] = level; }
        if (g->count - start > g->widest) g->widest = g->count - start;
        g->levels = level + 1U;
    }
}

/* Whether step b is between a and what a depends on, so naming c is noise. */
static bool implied(const struct step_graph *g, size_t a, size_t c) {
    size_t b;
    for (b = 0; b < g->count; b++) if (g->after[a][b] && g->after[b][c]) return true;
    return false;
}

bool step_graph_build(struct step_graph *g, const struct step_graph_item *items, size_t count) {
    bool closed[STEP_GRAPH_STEPS][STEP_GRAPH_STEPS];
    size_t i, j;
    memset(g, 0, sizeof(*g));
    if (!count || count > STEP_GRAPH_STEPS || !read_needs(items, count, g->after) || !close_needs(g->after, count)) return false;
    order_items(g, items, count);
    memcpy(closed, g->after, sizeof(closed));
    memset(g->after, 0, sizeof(g->after));
    for (i = 0; i < g->count; i++) for (j = 0; j < g->count; j++) g->after[i][j] = closed[g->item[i]][g->item[j]];
    for (i = 0; i < g->count; i++) for (j = 0; j < g->count; j++) g->needs[i][j] = g->after[i][j] && !implied(g, i, j);
    return g->count > 0;
}

size_t step_graph_position(const struct step_graph *g, size_t item) {
    size_t i;
    for (i = 0; i < g->count; i++) if (g->item[i] == item) return i;
    return SIZE_MAX;
}

void step_graph_name(char *out, size_t size, const char *name, size_t index, size_t total) {
    size_t used = strlen(out);
    const char *join = !index ? "" : index + 1U == total ? " and " : ", ";
    if (used + 1U < size) (void)snprintf(out + used, size - used, "%s%s", join, name);
}

/* Whether step i is one that step at needs, or with needed_by one that needs it. */
static bool linked(const struct step_graph *g, size_t at, size_t i, bool needed_by) {
    return needed_by ? g->needs[i][at] : g->needs[at][i];
}

void step_graph_names(const struct step_graph *g, size_t at, bool needed_by, char *out, size_t size) {
    size_t i, total = 0, index = 0;
    out[0] = '\0';
    for (i = 0; i < g->count; i++) total += linked(g, at, i, needed_by);
    for (i = 0; i < g->count; i++) {
        char rest[32];
        if (!linked(g, at, i, needed_by)) continue;
        /* Room for " and 127 more" is kept behind every name but the last. */
        if (index && index + 1U < total && strlen(out) + strlen(g->id[i]) + 24U > size) {
            (void)snprintf(rest, sizeof(rest), "%zu more", total - index);
            step_graph_name(out, size, rest, index, index + 1U);
            return;
        }
        step_graph_name(out, size, g->id[i], index++, total);
    }
}

static bool holds_result(const struct step_graph *g, const struct step_graph_work *work, size_t at, bool checks) {
    size_t i;
    if (!work[at].branch || work[at].check) return false;
    for (i = 0; i < g->count; i++) {
        if (checks && g->needs[i][at] && work[i].check) return true;
        if (!checks && g->needs[i][at] && work[i].branch) return false;
    }
    return !checks;
}

size_t step_graph_result(const struct step_graph *g, const struct step_graph_work *work) {
    size_t i, found = SIZE_MAX;
    bool checks = false;
    for (i = 0; i < g->count; i++) checks = checks || work[i].check;
    for (i = 0; i < g->count; i++) {
        if (!holds_result(g, work, i, checks)) continue;
        if (found != SIZE_MAX && strcmp(work[found].branch, work[i].branch)) return SIZE_MAX;
        found = i;
    }
    return found;
}

/* ---- the layout ----------------------------------------------------------- */

#define GAP_WIDE 3
#define GAP_NARROW 2
#define NAME_LEAST 3
#define CARD_LEAST 12

/* The rows a step takes. */
static int step_rows(const struct step_graph_layout *l) { return l->cards ? KT_CARD_HEIGHT : 1; }
/* From a slot's left edge to the column its lines use. */
static int slot_lead(const struct step_graph_layout *l, const struct step_graph_slot *s) { return l->cards && !s->via ? s->width / 2 : 0; }

/* Whether a line leads from slot a down to slot b on the next level. */
static bool leads(const struct step_graph *g, const struct step_graph_slot *a, const struct step_graph_slot *b) {
    return b->level == a->level + 1U && (b->via ? b->step == a->step : g->needs[b->step][a->step]);
}

static bool needed_below(const struct step_graph *g, size_t step, size_t level) {
    size_t i;
    for (i = 0; i < g->count; i++) if (g->needs[i][step] && g->level[i] > level) return true;
    return false;
}

static bool make_slots(const struct step_graph *g, struct step_graph_layout *l) {
    size_t level, i;
    for (level = 0; level < g->levels; level++) {
        l->first[level] = l->slot_count;
        for (i = 0; i < g->count; i++) {
            bool via = g->level[i] < level && needed_below(g, i, level);
            if (g->level[i] != level && !via) continue;
            if (l->slot_count == STEP_GRAPH_SLOTS) return false;
            l->slots[l->slot_count++] = (struct step_graph_slot){.step = i, .level = level, .via = via,
                .width = via ? 1 : 2 + kt_text_width(g->id[i]), .group = SIZE_MAX};
        }
    }
    l->first[level] = l->slot_count;
    return true;
}

/* The mean of x (or of the place in the row) over the slots linked to slot
 * at on the neighbouring level; own when there is none. */
static double linked_mean(const struct step_graph *g, const struct step_graph_layout *l, size_t at, bool above, bool by_x, double own) {
    const struct step_graph_slot *s = &l->slots[at];
    size_t i, level, count = 0;
    double sum = 0;
    if (above ? !s->level : s->level + 1U == g->levels) return own;
    level = above ? s->level - 1U : s->level + 1U;
    for (i = l->first[level]; i < l->first[level + 1U]; i++) {
        if (!(above ? leads(g, &l->slots[i], s) : leads(g, s, &l->slots[i]))) continue;
        sum += by_x ? (double)(l->slots[i].x + slot_lead(l, &l->slots[i])) : (double)(i - l->first[level]);
        count++;
    }
    if (!count) return own;
    return sum / (double)count - (by_x ? (double)slot_lead(l, s) : 0);
}

/* Puts the slots of a level in the order of what they are linked to, so
 * lines cross less. Equal ones keep their order. */
static void order_level(const struct step_graph *g, struct step_graph_layout *l, size_t level, bool above) {
    double key[STEP_GRAPH_SLOTS];
    size_t first = l->first[level], end = l->first[level + 1U], i, j;
    for (i = first; i < end; i++) key[i] = linked_mean(g, l, i, above, false, (double)(i - first));
    for (i = first + 1U; i < end; i++) {
        struct step_graph_slot s = l->slots[i];
        double k = key[i];
        for (j = i; j > first && key[j - 1U] > k; j--) { l->slots[j] = l->slots[j - 1U]; key[j] = key[j - 1U]; }
        l->slots[j] = s; key[j] = k;
    }
}

static int level_width(const struct step_graph_layout *l, size_t level, int gap) {
    int width = 0;
    size_t i;
    for (i = l->first[level]; i < l->first[level + 1U]; i++) width += l->slots[i].width + (i > l->first[level] ? gap : 0);
    return width;
}

/* Cuts the longest names of a level until it fits, down to bare marks. */
static bool fit_level(struct step_graph_layout *l, size_t level, int width) {
    int longest = 0;
    size_t i;
    for (i = l->first[level]; i < l->first[level + 1U]; i++) if (l->slots[i].width > longest) longest = l->slots[i].width;
    while (level_width(l, level, GAP_NARROW) > width) {
        if (longest <= 1) return false;
        longest = longest > 2 + NAME_LEAST ? longest - 1 : 1;
        for (i = l->first[level]; i < l->first[level + 1U]; i++) if (l->slots[i].width > longest) l->slots[i].width = longest;
    }
    return true;
}

/* Places a level as near as it can to what its slots are linked to: each
 * run of slots that would overlap moves as one block to its mean. */
static void place_level(const struct step_graph *g, struct step_graph_layout *l, size_t level, bool above, int width) {
    double want[STEP_GRAPH_SLOTS];
    size_t size[STEP_GRAPH_SLOTS], blocks = 0, first = l->first[level], end = l->first[level + 1U], i, at, k;
    int gap = level_width(l, level, GAP_WIDE) <= width ? GAP_WIDE : GAP_NARROW, offset = 0, room = width - level_width(l, level, gap);
    for (i = first; i < end; i++) {
        want[blocks] = linked_mean(g, l, i, above, true, (double)l->slots[i].x) - (double)offset;
        size[blocks++] = 1;
        offset += l->slots[i].width + gap;
        while (blocks > 1 && want[blocks - 2U] >= want[blocks - 1U]) {
            size_t total = size[blocks - 2U] + size[blocks - 1U];
            want[blocks - 2U] = (want[blocks - 2U] * (double)size[blocks - 2U] + want[blocks - 1U] * (double)size[blocks - 1U]) / (double)total;
            size[--blocks - 1U] = total;
        }
    }
    for (offset = 0, i = 0, at = first; i < blocks; i++) {
        int x = want[i] < 0 ? 0 : want[i] > (double)room ? room : (int)(want[i] + 0.5);
        for (k = 0; k < size[i]; k++, at++) {
            l->slots[at].x = x + offset;
            offset += l->slots[at].width + gap;
        }
    }
}

/* Every level from the top but the first, then from the bottom but the last. */
static void sweep(const struct step_graph *g, struct step_graph_layout *l, int width, bool above) {
    size_t i;
    for (i = 1; i < g->levels; i++) place_level(g, l, above ? i : g->levels - 1U - i, above, width);
}

static void sweep_order(const struct step_graph *g, struct step_graph_layout *l, bool above) {
    size_t i;
    for (i = 1; i < g->levels; i++) order_level(g, l, above ? i : g->levels - 1U - i, above);
}

/* Sweeps down and up until the rows settle. The last sweep decides which
 * side of a line stands straight: the step above it, or the one below. */
static void place_slots(const struct step_graph *g, struct step_graph_layout *l, int width, bool below) {
    size_t level, pass, i;
    int left = width;
    for (pass = 0; pass < 8U; pass++) sweep_order(g, l, pass % 2U == 0);
    for (level = 0; level < g->levels; level++) {
        int x = 0;
        for (i = l->first[level]; i < l->first[level + 1U]; i++) { l->slots[i].x = x; x += l->slots[i].width + GAP_NARROW; }
    }
    for (pass = 0; pass < (below ? 9U : 8U); pass++) sweep(g, l, width, pass % 2U == 0);
    for (i = 0; i < l->slot_count; i++) if (l->slots[i].x < left) left = l->slots[i].x;
    for (i = 0; i < l->slot_count; i++) l->slots[i].x -= left;
}

/* ---- the lines between two levels ----------------------------------------- */

static bool same_targets(const struct step_graph *g, const struct step_graph_layout *l, size_t a, size_t b) {
    size_t level = l->slots[a].level + 1U, i;
    for (i = l->first[level]; i < l->first[level + 1U]; i++)
        if (leads(g, &l->slots[a], &l->slots[i]) != leads(g, &l->slots[b], &l->slots[i])) return false;
    return true;
}

static bool has_targets(const struct step_graph *g, const struct step_graph_layout *l, size_t at) {
    size_t level = l->slots[at].level + 1U, i;
    for (i = l->first[level]; i < l->first[level + 1U]; i++) if (leads(g, &l->slots[at], &l->slots[i])) return true;
    return false;
}

/* Slots that lead to exactly the same steps share their lines; any others
 * keep their own, so no line suggests a need that is not there. */
static void group_level(const struct step_graph *g, struct step_graph_layout *l, size_t level) {
    size_t i, j, first = l->first[level], end = l->first[level + 1U];
    for (i = first; i < end; i++) {
        if (!has_targets(g, l, i)) continue;
        for (j = first; j < i; j++) if (l->slots[j].group != SIZE_MAX && same_targets(g, l, i, j)) break;
        if (j < i) l->slots[i].group = l->slots[j].group;
        else {
            l->groups[l->group_count] = (struct step_graph_group){.level = level, .track = -1};
            l->slots[i].group = l->group_count++;
        }
    }
}

/* Whether another group's line leaves the level above in column x. */
static bool column_taken(const struct step_graph_layout *l, size_t level, size_t group, int x) {
    size_t i;
    for (i = l->first[level]; i < l->first[level + 1U]; i++)
        if (l->slots[i].x == x && l->slots[i].group != SIZE_MAX && l->slots[i].group != group) return true;
    return false;
}

static bool group_leads(const struct step_graph *g, const struct step_graph_layout *l, size_t group, size_t target) {
    size_t i, level = l->groups[group].level;
    for (i = l->first[level]; i < l->first[level + 1U]; i++)
        if (l->slots[i].group == group) return leads(g, &l->slots[i], &l->slots[target]);
    return false;
}

/* Where each group's line arrives at a slot, step columns apart when several
 * do, and clear of lines that leave the level above in the same column. False
 * when the slot is too narrow for that. */
static bool target_ports(const struct step_graph *g, struct step_graph_layout *l, size_t target, size_t from, size_t end, int step) {
    const struct step_graph_slot *t = &l->slots[target];
    size_t group, kept = l->port_count;
    int x = t->x, last = t->x + t->width - 1, at;
    for (group = from; group < end; group++) {
        if (!group_leads(g, l, group, target)) continue;
        for (at = x; at < last && column_taken(l, t->level - 1U, group, at); at++) continue;
        if (at <= last && column_taken(l, t->level - 1U, group, at)) at = x;
        if (at > last || l->port_count == STEP_GRAPH_PORTS) { l->port_count = kept; return false; }
        l->ports[l->port_count++] = (struct step_graph_port){group, target, at};
        x = at + step;
    }
    return true;
}

static void widen(struct step_graph_group *group, int x) {
    if (x < group->left) group->left = x;
    if (x > group->right) group->right = x;
}

/* The columns each group spans; a line straight down needs no row. */
static void group_spans(struct step_graph_layout *l, size_t level, size_t from, size_t ports) {
    size_t i;
    for (i = from; i < l->group_count; i++) { l->groups[i].left = 1 << 20; l->groups[i].right = -1; }
    for (i = l->first[level]; i < l->first[level + 1U]; i++) if (l->slots[i].group != SIZE_MAX) widen(&l->groups[l->slots[i].group], l->slots[i].x);
    for (i = ports; i < l->port_count; i++) widen(&l->groups[l->ports[i].group], l->ports[i].x);
}

/* Whether group must stay above other: its line leaves the level above in a
 * column where other's arrives below. */
static bool must_precede(const struct step_graph_layout *l, size_t group, size_t other, size_t ports) {
    size_t i, k, level = l->groups[group].level;
    for (i = l->first[level]; i < l->first[level + 1U]; i++) {
        if (l->slots[i].group != group) continue;
        for (k = ports; k < l->port_count; k++) if (l->ports[k].group == other && l->ports[k].x == l->slots[i].x) return true;
    }
    return false;
}

static bool fits_track(const struct step_graph_layout *l, size_t group, int track, size_t from, size_t ports) {
    const struct step_graph_group *a = &l->groups[group];
    size_t i;
    for (i = from; i < l->group_count; i++) {
        const struct step_graph_group *b = &l->groups[i];
        if (i == group || b->left == b->right) continue;
        if (b->track == track && a->left <= b->right + 1 && b->left <= a->right + 1) return false;
        if ((b->track < 0 || b->track >= track) && must_precede(l, i, group, ports)) return false;
    }
    return true;
}

/* Gives every group that turns a row of its own columns. Returns the rows,
 * or 0 when groups wait on each other: any drawing would run two lines into
 * one column and show a need that is not there. */
static int assign_tracks(struct step_graph_layout *l, size_t from, size_t ports) {
    size_t i, left = 0;
    int track;
    for (i = from; i < l->group_count; i++) if (l->groups[i].left != l->groups[i].right) left++;
    for (track = 0; left; track++) {
        bool placed = false;
        for (i = from; i < l->group_count; i++) {
            struct step_graph_group *group = &l->groups[i];
            if (group->track >= 0 || group->left == group->right || !fits_track(l, i, track, from, ports)) continue;
            group->track = track; left--; placed = true;
        }
        if (!placed) return 0;
    }
    return track ? track : 1;
}

static bool place_lines(const struct step_graph *g, struct step_graph_layout *l) {
    size_t level, i;
    int y = 0, rows, tall = step_rows(l);
    for (level = 0; level < g->levels; level++) {
        size_t groups = l->group_count, ports = l->port_count;
        for (i = l->first[level]; i < l->first[level + 1U]; i++) l->slots[i].y = y;
        l->row[level] = y;
        y += tall;
        if (level + 1U == g->levels) break;
        group_level(g, l, level);
        for (i = l->first[level + 1U]; i < l->first[level + 2U]; i++)
            if (!target_ports(g, l, i, groups, l->group_count, 2) && !target_ports(g, l, i, groups, l->group_count, 1)) return false;
        group_spans(l, level, groups, ports);
        rows = assign_tracks(l, groups, ports);
        if (!rows) return false;
        y += rows + tall - 1;
    }
    l->height = y;
    return true;
}

/* Steps one after another read as a sentence: a -> b -> c, wrapped. */
static void place_chain(const struct step_graph *g, struct step_graph_layout *l, int width) {
    size_t i;
    int x = 0, y = 0;
    for (i = 0; i < g->count; i++) {
        struct step_graph_slot *s = &l->slots[i];
        if (s->width > width - 3) s->width = width - 3 > 2 + NAME_LEAST ? width - 3 : 1;
        if (i && x + 3 + s->width > width) { x = 0; y++; }
        s->x = i ? x + 3 : 0; s->y = y;
        x = s->x + s->width;
    }
    l->chain = true; l->height = y + 1;
}

/* From here on a card is where its lines are, not where its edge is. */
static void anchor_cards(struct step_graph_layout *l) {
    size_t i;
    for (i = 0; i < l->slot_count; i++) {
        struct step_graph_slot *s = &l->slots[i];
        s->lead = slot_lead(l, s);
        s->x += s->lead; s->width -= s->lead;
    }
}

static bool place_cards(const struct step_graph *g, int width, int card_width, struct step_graph_layout *l, bool below) {
    size_t level, i;
    memset(l, 0, sizeof(*l));
    l->cards = true;
    if (!g->count || width < CARD_LEAST || !make_slots(g, l)) return false;
    for (i = 0; i < l->slot_count; i++) if (!l->slots[i].via) l->slots[i].width = card_width;
    for (level = 0; level < g->levels; level++) if (!fit_level(l, level, width)) return false;
    for (i = 0; i < l->slot_count; i++) if (!l->slots[i].via && l->slots[i].width < CARD_LEAST) return false;
    place_slots(g, l, width, below);
    anchor_cards(l);
    return place_lines(g, l);
}

bool step_graph_place_cards(const struct step_graph *g, int width, int height, int card_width, struct step_graph_layout *l) {
    return (place_cards(g, width, card_width, l, true) && l->height <= height) ||
        (place_cards(g, width, card_width, l, false) && l->height <= height);
}

/* A column on each side is kept for the brackets round the selected step. */
static bool place(const struct step_graph *g, int width, struct step_graph_layout *l, bool below) {
    size_t level;
    memset(l, 0, sizeof(*l));
    width -= 2;
    if (!g->count || width < 1 || !make_slots(g, l)) return false;
    if (g->widest == 1U) { place_chain(g, l, width); return true; }
    for (level = 0; level < g->levels; level++) if (!fit_level(l, level, width)) return false;
    place_slots(g, l, width, below);
    return place_lines(g, l);
}

/* Of the two ways to settle the rows, the one that takes fewer rows. */
bool step_graph_place(const struct step_graph *g, int width, struct step_graph_layout *l) {
    int height = place(g, width, l, false) ? l->height : 0;
    return (place(g, width, l, true) && (!height || l->height < height)) || (height && place(g, width, l, false));
}

/* ---- drawing -------------------------------------------------------------- */

enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, LIT = 16 };
#define ROW_COLUMNS 512

static uint32_t line_glyph(unsigned char bits, bool unicode) {
    static const uint32_t lines[16] = {' ', 0x2502, 0x2502, 0x2502, 0x2500, 0x2518, 0x2510, 0x2524,
                                       0x2500, 0x2514, 0x250c, 0x251c, 0x2500, 0x2534, 0x252c, 0x253c};
    unsigned bend = bits & 15U;
    if (unicode) return lines[bend];
    return !bend ? ' ' : bend <= (UP | DOWN) ? '|' : !(bend & (UP | DOWN)) ? '-' : '+';
}

/* Whether the way from step a to step b goes through the selected step. */
static bool pair_lit(const struct step_graph *g, size_t a, size_t b, size_t selected) {
    if (selected == SIZE_MAX) return false;
    return ((b == selected || g->after[selected][b]) && g->after[selected][a]) ||
        ((a == selected || g->after[a][selected]) && g->after[b][selected]);
}

/* Whether any line slot s stands for, on its way to slot t (NULL: anywhere
 * below its level), is lit. */
static bool slot_lit(const struct step_graph *g, const struct step_graph_slot *s, const struct step_graph_slot *t, size_t selected) {
    size_t i;
    if (t && !t->via) return pair_lit(g, s->step, t->step, selected);
    for (i = 0; i < g->count; i++)
        if (g->needs[i][s->step] && g->level[i] > (t ? t->level : s->level) && pair_lit(g, s->step, i, selected)) return true;
    return false;
}

struct line_row { unsigned char cells[ROW_COLUMNS]; };

/* One stretch of a group's row, from the column a line comes down in to the
 * one it goes on in. */
static void row_stretch(struct line_row *r, int from, int to, bool lit) {
    int x, low = from < to ? from : to, high = from < to ? to : from;
    for (x = low; x <= high && x < ROW_COLUMNS; x++) {
        if (x > low) r->cells[x] |= LEFT;
        if (x < high) r->cells[x] |= RIGHT;
        if (lit) r->cells[x] |= LIT;
    }
}

/* A line that passes or bends in column x of this row. One that passes
 * through another group's row interrupts it: they cross, they do not join. */
static void row_drop(struct line_row *r, int x, int track, int row, bool upper, bool lit) {
    unsigned char bits = (unsigned char)(lit ? LIT : 0);
    if (x >= ROW_COLUMNS) return;
    if (track == row) { r->cells[x] |= (unsigned char)(bits | (upper ? UP : DOWN)); return; }
    if (track >= 0 && (upper ? row > track : row < track)) return;
    r->cells[x] = (unsigned char)((r->cells[x] & (UP | DOWN | LIT) ? r->cells[x] & LIT : 0) | bits | UP | DOWN);
}

static void group_row(const struct step_graph *g, const struct step_graph_layout *l, size_t group, int row, size_t selected,
                      struct line_row *r, bool drops) {
    size_t i, k, level = l->groups[group].level;
    int track = l->groups[group].track;
    for (i = l->first[level]; i < l->first[level + 1U]; i++) {
        const struct step_graph_slot *s = &l->slots[i];
        bool any = false;
        if (s->group != group) continue;
        for (k = 0; k < l->port_count; k++) {
            const struct step_graph_port *p = &l->ports[k];
            bool lit;
            if (p->group != group) continue;
            lit = slot_lit(g, s, &l->slots[p->slot], selected); any = any || lit;
            if (drops) row_drop(r, p->x, track, row, false, lit);
            else if (track == row) row_stretch(r, s->x, p->x, lit);
        }
        if (drops) row_drop(r, s->x, track, row, true, any);
    }
}

/* The rows of a level's groups first, then the upright lines over them. */
static void level_row(const struct step_graph *g, const struct step_graph_layout *l, size_t level, int row, size_t selected, struct line_row *r) {
    size_t i;
    memset(r, 0, sizeof(*r));
    for (i = 0; i < l->group_count; i++) if (l->groups[i].level == level) group_row(g, l, i, row, selected, r, false);
    for (i = 0; i < l->group_count; i++) if (l->groups[i].level == level) group_row(g, l, i, row, selected, r, true);
}

static void draw_lines(struct kt_canvas *c, int x, int y, const struct step_graph *g, const struct step_graph_layout *l,
                       size_t level, size_t selected) {
    int row, tall = step_rows(l), rows = l->row[level + 1U] - l->row[level] - tall, at;
    struct line_row r;
    for (row = 0; row < rows; row++) {
        level_row(g, l, level, row, selected, &r);
        for (at = 0; at < ROW_COLUMNS; at++)
            if (r.cells[at] & 15U) kt_put(c, x + at, y + l->row[level] + tall + row, line_glyph(r.cells[at], c->unicode), r.cells[at] & LIT ? KT_FOCUS : KT_FAINT);
    }
}

static void draw_arrows(struct kt_canvas *c, int x, int y, const struct step_graph *g, const struct step_graph_layout *l, size_t selected) {
    size_t i;
    for (i = 1; i < l->slot_count; i++)
        kt_put(c, x + l->slots[i].x - 2, y + l->slots[i].y, c->unicode ? 0x2192 : '>',
               pair_lit(g, l->slots[i - 1U].step, l->slots[i].step, selected) ? KT_FOCUS : KT_FAINT);
}

static void draw_step(struct kt_canvas *c, int x, int y, const struct step_graph *g, const struct step_graph_slot *s,
                      const struct step_graph_look *look, size_t selected) {
    bool lit = selected != SIZE_MAX && (g->after[selected][s->step] || g->after[s->step][selected]);
    struct kt_style style = s->step == selected ? KT_STRONG : lit ? KT_FOCUS : look->style;
    kt_text(c, (struct kt_rect){x, y, 1, 1}, look->mark, look->mark_style);
    if (s->width > 2) kt_text_aligned(c, (struct kt_rect){x + 2, y, s->width - 2, 1}, g->id[s->step], KT_ALIGN_LEFT, style);
    if (s->step != selected) return;
    kt_put(c, x - 1, y, '[', KT_FOCUS);
    kt_put(c, x + s->width, y, ']', KT_FOCUS);
}

static void draw_card(struct kt_canvas *c, int x, int y, const struct step_graph *g, const struct step_graph_slot *s,
                      const struct step_graph_look *look, size_t selected) {
    struct kt_card card = {.glyph = look->mark, .title = g->id[s->step], .detail = look->detail,
                           .tone = look->mark_style.fg, .selected = s->step == selected,
                           .active = look->active, .phase = look->phase};
    kt_card_view(&card, c, (struct kt_rect){x - s->lead, y, s->width + s->lead, KT_CARD_HEIGHT});
}

/* A line passing a level goes straight through its rows. */
static void draw_passing(struct kt_canvas *c, int x, int y, int rows, bool lit) {
    while (rows-- > 0) kt_put(c, x, y++, line_glyph(UP | DOWN, c->unicode), lit ? KT_FOCUS : KT_FAINT);
}

void step_graph_draw(struct kt_canvas *c, int x, int y, const struct step_graph *g, const struct step_graph_layout *l,
                     const struct step_graph_look *looks, size_t selected) {
    size_t i;
    if (!l->cards) x++;
    for (i = 0; i < l->slot_count; i++) {
        const struct step_graph_slot *s = &l->slots[i];
        if (s->via) draw_passing(c, x + s->x, y + s->y, step_rows(l), slot_lit(g, s, NULL, selected));
        else if (l->cards) draw_card(c, x + s->x, y + s->y, g, s, &looks[s->step], selected);
        else draw_step(c, x + s->x, y + s->y, g, s, &looks[s->step], selected);
    }
    if (l->chain) { draw_arrows(c, x, y, g, l, selected); return; }
    for (i = 0; i + 1U < g->levels; i++) draw_lines(c, x, y, g, l, i, selected);
}
