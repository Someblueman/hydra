#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "fleet/task/task.h"
#include "hydra_text.h"
#include <stdlib.h>
#include <string.h>

/* Fan-out. A part with "each" stands for one part for every item of that
 * list: {"id": "port", "each": ["auth", "billing"], "plan": {...}} becomes the
 * parts port-auth and port-billing. In the copy, "{each}" in any text is the
 * item's value, and in needs the item's id, so that the copies of two such
 * parts can follow each other one by one. A part that needs "port" needs all
 * of its copies. What comes out has ordinary parts only. */
#define EACH_ITEMS 32U
#define EACH_MARK "{each}"

/* The id and the value of an item: a string that is an id stands for both. */
static bool item_of(json_object *item, const char **id, const char **value) {
    const char *const keys[] = {"id", "value", NULL};
    if (json_object_is_type(item, json_type_string)) { *id = *value = json_object_get_string(item); return plan_id(*id); }
    if (!json_object_is_type(item, json_type_object) || !task_keys(item, keys)) return false;
    *id = f_string(item, "id");
    *value = f_string(item, "value");
    return *id && plan_id(*id) && *value && (*value)[0] && strlen(*value) <= EPIC_TEXT;
}

static json_object *with_item(json_object *value, const char *text);

static json_object *text_with(const char *source, const char *text) {
    struct hydra_text out = {0};
    const char *at;
    char *made;
    json_object *result;
    while ((at = strstr(source, EACH_MARK))) {
        hydra_text_format(&out, "%.*s%s", (int)(at - source), source, text);
        source = at + strlen(EACH_MARK);
    }
    hydra_text_add(&out, source);
    made = hydra_text_take(&out);
    result = json_object_new_string(made ? made : "");
    free(made);
    return result;
}

static json_object *object_with(json_object *value, const char *text) {
    json_object *out = json_object_new_object();
    json_object_object_foreach(value, key, member) json_object_object_add(out, key, with_item(member, text));
    return out;
}

/* A copy of value in which every text names the item. */
static json_object *with_item(json_object *value, const char *text) {
    json_object *out;
    if (json_object_is_type(value, json_type_string)) return text_with(json_object_get_string(value), text);
    if (json_object_is_type(value, json_type_object)) return object_with(value, text);
    if (!json_object_is_type(value, json_type_array)) return json_object_get(value);
    out = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(value); i++) json_object_array_add(out, with_item(json_object_array_get_idx(value, i), text));
    return out;
}

/* One copy of a part for one item. */
static json_object *copy_for(json_object *part, const char *id, const char *value) {
    json_object *out = json_object_new_object();
    char name[2 * EPIC_PART_LIMIT + 2];
    if (f_format(name, sizeof(name), "%s-%s", f_string(part, "id"), id)) name[0] = '\0';
    json_object_object_foreach(part, key, member) {
        if (!strcmp(key, "each") || !strcmp(key, "id")) continue;
        json_object_object_add(out, key, with_item(member, strcmp(key, "needs") ? value : id));
    }
    json_object_object_add(out, "id", json_object_new_string(name));
    return out;
}

/* Adds the copies of a part with "each" to out, and their ids to copies. */
static bool fan_out(json_object *part, json_object *out, json_object *copies) {
    json_object *each = f_field(part, "each");
    if (!plan_list(each, 1, EACH_ITEMS) || f_field(part, "milestone") || !plan_id(f_string(part, "id"))) return false;
    for (size_t i = 0; i < json_object_array_length(each); i++) {
        const char *id = NULL, *value = NULL;
        json_object *copy;
        if (!item_of(json_object_array_get_idx(each, i), &id, &value)) return false;
        copy = copy_for(part, id, value);
        json_object_array_add(copies, json_object_new_string(f_string(copy, "id")));
        json_object_array_add(out, copy);
    }
    return true;
}

/* A part that needs one with "each" needs every copy of it. */
static void fan_in(json_object *part, json_object *groups) {
    json_object *needs = f_field(part, "needs"), *out;
    if (!json_object_is_type(needs, json_type_array)) return;
    out = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(needs); i++) {
        json_object *need = json_object_array_get_idx(needs, i), *copies = f_field(groups, f_text(need) ? f_text(need) : "");
        if (!copies) { json_object_array_add(out, json_object_get(need)); continue; }
        for (size_t j = 0; j < json_object_array_length(copies); j++) json_object_array_add(out, json_object_get(json_object_array_get_idx(copies, j)));
    }
    json_object_object_add(part, "needs", out);
}

/* The copies of part i, or the part itself, go to out. */
static void written_out(json_object *part, size_t i, json_object *out, json_object *groups, json_object *errors) {
    json_object *copies;
    char path[80];
    if (!json_object_is_type(part, json_type_object) || !f_field(part, "each")) { json_object_array_add(out, plan_canonical(part)); return; }
    copies = json_object_new_array();
    if (!fan_out(part, out, copies) && !f_format(path, sizeof(path), "parts[%zu]", i))
        plan_error(errors, path, "invalid_part", "each is a list of 1 to 32 items, each an id or {\"id\", \"value\"}, on a part with an id that is no milestone; the copies are named <part>-<item>");
    /* Two such parts under one name would leave what needs it with the copies of one. */
    if (f_field(groups, f_string(part, "id") ? f_string(part, "id") : "")) plan_error(errors, "parts", "duplicate_part", "two parts with each have the same id");
    json_object_object_add(groups, f_string(part, "id") ? f_string(part, "id") : "", copies);
}

json_object *epic_fan_out(json_object *parts, json_object *errors) {
    json_object *out = json_object_new_array(), *groups = json_object_new_object();
    for (size_t i = 0; i < json_object_array_length(parts); i++) written_out(json_object_array_get_idx(parts, i), i, out, groups, errors);
    for (size_t i = 0; i < json_object_array_length(out); i++) {
        json_object *part = json_object_array_get_idx(out, i);
        if (!json_object_is_type(part, json_type_object)) continue;
        if (f_field(groups, f_string(part, "id") ? f_string(part, "id") : "")) plan_error(errors, "parts", "duplicate_part", "a part has the id of a part with each");
        fan_in(part, groups);
    }
    json_object_put(groups);
    return out;
}
