#ifndef HYDRA_FLEET_SUPPORT_SHAPE_H
#define HYDRA_FLEET_SUPPORT_SHAPE_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <json-c/json.h>
#include <stddef.h>
#include <stdint.h>

/* One description per JSON record, used to check it, read it into a C struct
 * and write it again, so the three cannot drift apart:
 *
 *   static const struct f_member members[] = {
 *       {.key = "schema_version", .kind = F_NUMBER, .least = 1, .most = 1},
 *       {.key = "target", .kind = F_TEXT, F_AT(struct host, target)},
 *       {.key = "home", .kind = F_TEXT, .may_lack = true, F_AT(struct host, home)},
 *       {.key = NULL}};
 *   static const struct f_shape shape = {.members = members};
 *
 * A member that breaks its rule is named with its place, such as
 * "tasks[3].waiting.reason", so an error can say more than "malformed". */
enum f_kind { F_TEXT, F_NUMBER, F_FLAG, F_RECORD, F_TEXTS, F_RECORDS };
struct f_shape;
struct f_member {
    const char *key;
    enum f_kind kind;
    /* The member may be absent or null. It is then left out when written,
     * unless keep is set. */
    bool may_lack, keep;
    /* Bytes of a text (most 0: what its C field holds, or no limit without
     * one), value of a number, or items of a list. */
    int64_t least, most;
    int64_t each;                  /* F_TEXTS: the most bytes of one item */
    const char *const *words;      /* F_TEXT: the only values, NULL-terminated */
    const struct f_shape *of;      /* F_RECORD, F_RECORDS; NULL: any object */
    /* A further rule and how to say it, such as "must be an absolute path". */
    bool (*fits)(json_object *value);
    const char *says;
    /* The C field: a char array, an int64_t or a bool. size 0 has none. */
    size_t at, size;
};
#define F_AT(type, field) .at = offsetof(type, field), .size = sizeof(((type *)0)->field)
/* closed refuses members that are not listed; otherwise they are ignored. */
struct f_shape { const struct f_member *members; bool closed; };

/* Text never has control characters or an embedded NUL. Where a rule is broken
 * why, unless NULL, gets one sentence without a full stop. */
HYDRA_MUST_USE bool f_shape_fits(json_object *value, const struct f_shape *shape, struct hydra_text *why);
/* Fills the C fields; nothing is changed when the value does not fit. The
 * field of an absent member becomes empty, 0 or false. */
HYDRA_MUST_USE bool f_shape_read(json_object *value, const struct f_shape *shape, void *record, struct hydra_text *why);
/* The record as a new object in the order of the members. A number with one
 * allowed value is written without a C field. */
json_object *f_shape_write(const void *record, const struct f_shape *shape);
#endif
