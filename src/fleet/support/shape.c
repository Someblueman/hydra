#include "fleet/support/shape.h"
#include "fleet/support/json.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* Where a value stands in its record, from the inside out. */
struct place { const struct place *in; const char *key; size_t item; bool listed; };

static void say_place(struct hydra_text *why, const struct place *place) {
    if (!place->in) return;
    say_place(why, place->in);
    if (place->listed) hydra_text_format(why, "[%zu]", place->item);
    else hydra_text_format(why, "%s%s", place->in->in ? "." : "", place->key);
}
static bool refuse(struct hydra_text *why, const struct place *place, const char *rule) {
    if (!why) return false;
    if (place->in) say_place(why, place); else hydra_text_add(why, "the record");
    hydra_text_format(why, " %s", rule);
    return false;
}
static bool out_of_range(struct hydra_text *why, const struct place *place, const char *what, int64_t least, int64_t most) {
    struct hydra_text rule = {0}; char *text;
    if (!why) return false;
    if (least == most) hydra_text_format(&rule, "must %s %" PRId64, what, least);
    else hydra_text_format(&rule, "must %s %" PRId64 " to %" PRId64, what, least, most);
    text = hydra_text_take(&rule);
    refuse(why, place, text ? text : "is out of range");
    free(text);
    return false;
}

static bool record_fits(json_object *value, const struct f_shape *shape, const struct place *place, struct hydra_text *why);

static int64_t text_limit(const struct f_member *member) {
    if (member->most) return member->most;
    return member->size ? (int64_t)member->size - 1 : INT64_MAX;
}
static bool bytes_fit(json_object *value, int64_t least, int64_t most, const struct place *place, struct hydra_text *why) {
    const char *text = f_text(value);
    if (!text) return refuse(why, place, "must be text");
    if (!f_safe_text(text, SIZE_MAX)) return refuse(why, place, "has a control character");
    if ((int64_t)strlen(text) < least) return refuse(why, place, least == 1 ? "is empty" : "is too short");
    if ((int64_t)strlen(text) <= most) return true;
    if (why) { refuse(why, place, "is longer than "); hydra_text_format(why, "%" PRId64 " bytes", most); }
    return false;
}
static bool text_fits(json_object *value, const struct f_member *member, const struct place *place, struct hydra_text *why) {
    if (!bytes_fit(value, member->least, text_limit(member), place, why)) return false;
    return !member->words || f_listed(member->words, f_text(value)) || refuse(why, place, "is not one of the known values");
}
static bool number_fits(json_object *value, const struct f_member *member, const struct place *place, struct hydra_text *why) {
    int64_t number = json_object_get_int64(value);
    if (!json_object_is_type(value, json_type_int)) return refuse(why, place, "must be a whole number");
    return (number >= member->least && number <= member->most) || out_of_range(why, place, "be", member->least, member->most);
}
static bool list_fits(json_object *value, const struct f_member *member, const struct place *place, struct hydra_text *why) {
    size_t count;
    if (!json_object_is_type(value, json_type_array)) return refuse(why, place, "must be a list");
    count = json_object_array_length(value);
    if ((int64_t)count < member->least || (int64_t)count > member->most) return out_of_range(why, place, "have this many items:", member->least, member->most);
    for (size_t i = 0; i < count; i++) {
        json_object *item = json_object_array_get_idx(value, i);
        const struct place inside = {.in = place, .item = i, .listed = true};
        if (member->kind == F_TEXTS ? !bytes_fit(item, 0, member->each ? member->each : INT64_MAX, &inside, why) : !record_fits(item, member->of, &inside, why)) return false;
    }
    return true;
}
static bool kind_fits(json_object *value, const struct f_member *member, const struct place *place, struct hydra_text *why) {
    switch (member->kind) {
    case F_TEXT: return text_fits(value, member, place, why);
    case F_NUMBER: return number_fits(value, member, place, why);
    case F_FLAG: return json_object_is_type(value, json_type_boolean) || refuse(why, place, "must be true or false");
    case F_RECORD: return record_fits(value, member->of, place, why);
    default: return list_fits(value, member, place, why);
    }
}
static bool member_fits(json_object *value, const struct f_member *member, const struct place *place, struct hydra_text *why) {
    if (!value) return member->may_lack || refuse(why, place, "is missing");
    if (!kind_fits(value, member, place, why)) return false;
    return !member->fits || member->fits(value) || refuse(why, place, member->says);
}
static bool only_listed(json_object *value, const struct f_shape *shape, const struct place *place, struct hydra_text *why) {
    json_object_object_foreach(value, key, ignored) {
        const struct f_member *member = shape->members;
        (void)ignored;
        while (member->key && strcmp(member->key, key)) member++;
        if (!member->key) return refuse(why, &(struct place){.in = place, .key = f_safe_text(key, 65) ? key : "a member"}, "is not known here");
    }
    return true;
}
static bool record_fits(json_object *value, const struct f_shape *shape, const struct place *place, struct hydra_text *why) {
    if (!json_object_is_type(value, json_type_object)) return refuse(why, place, "must be an object");
    if (!shape) return true;
    for (const struct f_member *member = shape->members; member->key; member++)
        if (!member_fits(f_field(value, member->key), member, &(struct place){.in = place, .key = member->key}, why)) return false;
    return !shape->closed || only_listed(value, shape, place, why);
}
bool f_shape_fits(json_object *value, const struct f_shape *shape, struct hydra_text *why) {
    return record_fits(value, shape, &(struct place){0}, why);
}

static void field_read(json_object *value, const struct f_member *member, void *field) {
    const char *text = f_text(value);
    int64_t number = json_object_get_int64(value);
    bool flag = json_object_get_boolean(value);
    memset(field, 0, member->size);
    if (!value) return;
    if (member->kind == F_TEXT) memcpy(field, text, strlen(text) + 1);
    else if (member->kind == F_NUMBER) memcpy(field, &number, sizeof(number));
    else memcpy(field, &flag, sizeof(flag));
}
/* A text field may be smaller than the member's own limit allows. */
static bool fields_hold(json_object *value, const struct f_shape *shape, struct hydra_text *why) {
    const struct place top = {0};
    for (const struct f_member *member = shape->members; member->key; member++) {
        json_object *text = f_field(value, member->key);
        if (member->size && member->kind == F_TEXT && text &&
            !bytes_fit(text, 0, (int64_t)member->size - 1, &(struct place){.in = &top, .key = member->key}, why)) return false;
    }
    return true;
}
bool f_shape_read(json_object *value, const struct f_shape *shape, void *record, struct hydra_text *why) {
    if (!f_shape_fits(value, shape, why) || !fields_hold(value, shape, why)) return false;
    for (const struct f_member *member = shape->members; member->key; member++)
        if (member->size) field_read(f_field(value, member->key), member, (char *)record + member->at);
    return true;
}

static json_object *field_value(const struct f_member *member, const void *record) {
    const char *field = (const char *)record + member->at;
    int64_t number = member->least; bool flag;
    if (member->kind == F_TEXT) return *field || member->keep || !member->may_lack ? json_object_new_string(field) : NULL;
    if (member->kind == F_NUMBER) {
        if (member->size) memcpy(&number, field, sizeof(number));
        return number || member->keep || !member->may_lack ? json_object_new_int64(number) : NULL;
    }
    memcpy(&flag, field, sizeof(flag));
    return flag || member->keep || !member->may_lack ? json_object_new_boolean(flag) : NULL;
}
json_object *f_shape_write(const void *record, const struct f_shape *shape) {
    json_object *out = json_object_new_object();
    for (const struct f_member *member = shape->members; member->key; member++) {
        json_object *value = member->size || (member->kind == F_NUMBER && member->least == member->most) ? field_value(member, record) : NULL;
        if (value) json_object_object_add(out, member->key, value);
    }
    return out;
}
