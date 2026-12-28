#include "fleet/retention/retention.h"
#include <stdlib.h>
#include <string.h>

static int by_name(const void *a, const void *b) {
    const struct rt_link *left = a, *right = b;
    int order = strcmp(left->name, right->name);
    return order ? order : (left->record > right->record) - (left->record < right->record);
}
/* The first link of that name; an ID may name records of several projects. */
static size_t link_first(const struct rt_inventory *inventory, const char *name) {
    size_t low = 0, high = inventory->link_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (strcmp(inventory->links[middle].name, name) < 0) low = middle + 1;
        else high = middle;
    }
    return low;
}
static bool link_is(const struct rt_inventory *inventory, size_t at, const char *name) {
    return at < inventory->link_count && !strcmp(inventory->links[at].name, name);
}
/* Protects what refs names and pushes it for its own references. */
static void protect_named(struct rt_inventory *inventory, json_object *refs, size_t *pending, size_t *count) {
    json_object_object_foreach(refs, name, unused) {
        (void)unused;
        for (size_t at = link_first(inventory, name); link_is(inventory, at, name); at++) {
            struct rt_record *to = &inventory->records[inventory->links[at].record];
            if (to->protected || to->done) continue;
            to->protected = true; to->reason = "referenced_evidence";
            pending[(*count)++] = inventory->links[at].record;
        }
    }
}
/* Every record is pushed at most once: when it becomes protected. */
int rt_protect(struct rt_inventory *inventory, json_object *refs) {
    size_t *pending = malloc((inventory->count + 1) * sizeof(*pending)), count = 0;
    if (!pending) return -1;
    protect_named(inventory, refs, pending, &count);
    while (count) protect_named(inventory, inventory->records[pending[--count]].refs, pending, &count);
    free(pending); return 0;
}
/* All still-retained roots preserve their complete local reference closure.
 * Ambiguous run IDs protect every matching record, never the first match. */
int rt_links_init(struct rt_inventory *inventory) {
    inventory->links = malloc((inventory->count * 2 + 1) * sizeof(*inventory->links));
    if (!inventory->links) return -1;
    for (size_t i = 0; i < inventory->count; i++) {
        struct rt_record *record = &inventory->records[i];
        inventory->links[inventory->link_count++] = (struct rt_link){record->id, i};
        if (*record->submission_key) inventory->links[inventory->link_count++] = (struct rt_link){record->submission_key, i};
    }
    qsort(inventory->links, inventory->link_count, sizeof(*inventory->links), by_name);
    for (size_t i = 0; i < inventory->count; i++) {
        struct rt_record *record = &inventory->records[i];
        if (record->protected && strcmp(record->reason, "referenced_evidence") && rt_protect(inventory, record->refs)) return -1;
    }
    return 0;
}
static size_t group_of(size_t *parent, size_t at) {
    while (parent[at] != at) { parent[at] = parent[parent[at]]; at = parent[at]; }
    return at;
}
static void group_join(const struct rt_inventory *inventory, size_t *parent, size_t from) {
    json_object_object_foreach(inventory->records[from].refs, name, unused) {
        (void)unused;
        for (size_t at = link_first(inventory, name); link_is(inventory, at, name); at++) {
            size_t to = inventory->links[at].record, a, b;
            if (inventory->records[to].protected) continue;
            a = group_of(parent, from); b = group_of(parent, to);
            if (a < b) parent[b] = a;
            else parent[a] = b;
        }
    }
}
int rt_groups(const struct rt_inventory *inventory, size_t **head, size_t **next) {
    size_t count = inventory->count, *parent = malloc((count + 1) * sizeof(*parent));
    *head = malloc((count + 1) * sizeof(**head)); *next = malloc((count + 1) * sizeof(**next));
    if (!parent || !*head || !*next) { free(parent); free(*head); free(*next); *head = *next = NULL; return -1; }
    for (size_t i = 0; i < count; i++) { parent[i] = i; (*head)[i] = (*next)[i] = count; }
    for (size_t i = 0; i < count; i++) if (!inventory->records[i].protected) group_join(inventory, parent, i);
    for (size_t i = count; i-- > 0;) {
        size_t first = group_of(parent, i);
        if (inventory->records[i].protected) continue;
        (*next)[i] = (*head)[first]; (*head)[first] = i;
    }
    free(parent); return 0;
}
