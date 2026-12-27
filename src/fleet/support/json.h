#ifndef HYDRA_FLEET_SUPPORT_JSON_H
#define HYDRA_FLEET_SUPPORT_JSON_H
#include "fleet/fleet.h"
#include "fleet/support/files.h"
#include <json-c/json.h>

/* Input strings/objects are borrowed. Parsers and envelope constructors return
 * caller-owned JSON. Accessors f_field/f_text/f_string return borrowed values. */
json_object *f_parse(const char *text);
json_object *f_parse_value(const char *text);
json_object *f_read_json(const char *path, size_t limit);
/* Reads a record that may legally be absent. F_FOUND: *out is caller-owned.
 * F_MISSING: nothing is there. F_BROKEN: something is there, or may be, and
 * could not be read as one JSON value; never act as if it were missing. */
HYDRA_MUST_USE enum f_presence f_load_json(const char *path, size_t limit, json_object **out);
json_object *f_error(const char *command, const char *code, const char *message);
/* Takes ownership of data, including NULL. */
json_object *f_success(const char *command, json_object *data);
bool f_number_is(json_object *obj, const char *key, int expected);
/* NUL-free text or NULL; lifetime belongs to the JSON value. */
const char *f_text(json_object *value);
const char *f_string(json_object *obj, const char *key);
json_object *f_field(json_object *obj, const char *key);
void f_string_add(json_object *obj, const char *key, const char *value);
void f_int_add(json_object *obj, const char *key, int64_t value);
/* These two store null for a NULL string and for a negative number. */
void f_nullable_add(json_object *obj, const char *key, const char *value);
void f_nullable_int_add(json_object *obj, const char *key, int64_t value);
/* Shares from's member other as to's member key; null when it has none. */
void f_copy_field(json_object *to, const char *key, json_object *from, const char *other);
/* Whether a's member key and b's member other are the same string. */
bool f_equal(json_object *a, const char *key, json_object *b, const char *other);
/* Whether value is in a NULL-terminated list, or a string in a JSON array. */
int f_string_order(const void *a, const void *b); /* qsort comparator for an array of char * */
bool f_listed(const char *const names[], const char *value);
bool f_json_listed(json_object *array, const char *value);
/* Whether text is shorter than limit and has no control characters. */
bool f_safe_text(const char *text, size_t limit);
/* The bytes of the UTF-8 sequence at text (NUL is one); 0 when it is not
 * well formed or cut off by the end of input. */
size_t f_utf8_sequence(const unsigned char *text, size_t available);
int f_emit(json_object *obj);
#endif
