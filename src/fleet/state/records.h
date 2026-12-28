#ifndef HYDRA_FLEET_STATE_RECORDS_H
#define HYDRA_FLEET_STATE_RECORDS_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdint.h>

/* Records that are directories with one value per file, as lib/state_v2.sh
 * keeps them, and the log beside them. */

/* Whether text is an ID of any kind, as hydra_valid_id in lib/identity.sh
 * says: head_, run_ and so on, then hexadecimal digits. */
bool f_id(const char *text);
/* The value, to free; "" when the record has none. NULL only without memory. */
char *f_record_text(const char *directory, const char *name);
/* The value in a buffer; "" when there is none or it does not fit. */
void f_record_copy(const char *directory, const char *name, char *out, size_t size);
/* A decimal value; 0 for anything else. */
int64_t f_record_number(const char *directory, const char *name);
bool f_record_is(const char *directory, const char *name, const char *value);
bool f_record_has(const char *directory, const char *name);
/* Whether the record has a file, or a directory, of this name. */
bool f_record_file(const char *directory, const char *name);
bool f_record_directory(const char *directory, const char *name);
/* Saves a value in place of the old one, whole or not at all. */
HYDRA_MUST_USE bool f_record_put(const char *directory, const char *name, const char *value);
HYDRA_MUST_USE bool f_record_put_number(const char *directory, const char *name, int64_t value);
/* A new, private directory. */
HYDRA_MUST_USE bool f_record_make(const char *directory, const char *name);

/* The digest that git gives a file of the record. */
HYDRA_MUST_USE bool f_record_digest(const char *directory, const char *name, char digest[72]);

/* Adds a line to directory/events.jsonl: its number, the time, subject (the
 * JSON members that name the record), the type and the detail. The caller
 * holds the record's lock. */
HYDRA_MUST_USE bool f_record_log(const char *directory, const char *subject, const char *type, const char *detail);
/* Adds a JSON string to a text. */
void f_add_json(struct hydra_text *text, const char *value);
/* The names in a directory that start with prefix, in byte order; never a
 * hidden one, which is a record still being written. None when the directory
 * cannot be read. False only without memory; free with f_names_free. */
struct f_names { char **names; size_t count; };
HYDRA_MUST_USE bool f_names_load(struct f_names *names, const char *directory, const char *prefix);
void f_names_free(struct f_names *names);
#endif
