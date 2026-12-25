#define _POSIX_C_SOURCE 200809L
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/sha256.h"
#include "fleet/plan/plan.h"
#include "fleet/task/task.h"
#include "fleet/workflow/workflow_data.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* JSON-C accepts repeated object members. This small structural walk checks
 * decoded member names before the normal strict parser handles values/types. */
static void whitespace(const char **p) { while (isspace((unsigned char)**p)) (*p)++; }
static json_object *string_token(const char **p) {
    const char *start = *p; char *copy; size_t length; json_object *value;
    if (*(*p)++ != '"') return NULL;
    while (**p && **p != '"') { if (**p == '\\' && (*p)[1]) (*p)++; (*p)++; }
    if (!**p) return NULL;
    (*p)++; length = (size_t)(*p - start);
    copy = malloc(length + 1); if (!copy) return NULL;
    memcpy(copy, start, length); copy[length] = '\0'; value = f_parse_value(copy); free(copy); return value;
}
static bool member_name(json_object *key) {
    const char *name = f_text(key);
    return name && strlen(name) == (size_t)json_object_get_string_len(key);
}
static bool primitive_token(const char **p) {
    const char *start = *p; char *end;
    while (**p && !strchr(",]} \r\n\t", **p)) (*p)++;
    if (*p == start) return false;
    errno = 0; (void)strtoll(start, &end, 10);
    /* JSON-C saturates out-of-range integer tokens. Never accept that lossy parse.
     * Decimal/exponent tokens and keywords still go through the strict parser. */
    return end != *p || errno != ERANGE;
}
static bool unique_members(const char **p, unsigned depth) {
    char close; json_object *names = NULL; bool object, ok = false;
    whitespace(p); if (depth > 32 || !**p) return false;
    if (**p == '"') { json_object *s = string_token(p); ok = s != NULL; json_object_put(s); return ok; }
    if (**p != '{' && **p != '[') {
        return primitive_token(p);
    }
    object = **p == '{'; close = object ? '}' : ']'; (*p)++;
    if (object) names = json_object_new_object();
    whitespace(p); if (**p == close) { (*p)++; ok = true; goto done; }
    for (;;) {
        if (object) {
            json_object *key; const char *name;
            whitespace(p); if (**p != '"' || !(key = string_token(p))) goto done;
            name = f_text(key);
            if (!member_name(key) || f_field(names, name)) { json_object_put(key); goto done; }
            json_object_object_add(names, name, json_object_new_boolean(true)); json_object_put(key);
            whitespace(p); if (*(*p)++ != ':') goto done;
        }
        if (!unique_members(p, depth + 1)) goto done;
        whitespace(p); if (**p == close) { (*p)++; ok = true; goto done; }
        if (**p != ',') goto done;
        (*p)++;
    }
done:
    json_object_put(names); return ok;
}
bool plan_json_unique(const char *text) {
    const char *p = text;
    if (!text || !unique_members(&p, 0)) return false;
    whitespace(&p); return !*p;
}
json_object *plan_read(const char *path) {
    char *text = malloc(PLAN_LIMIT + 1); json_object *value = NULL;
    FILE *file = fopen(path, "rb"); size_t length;
    if (!text || !file) goto done;
    length = fread(text, 1, PLAN_LIMIT + 1, file);
    if (ferror(file) || length > PLAN_LIMIT || memchr(text, '\0', length)) goto done;
    text[length] = '\0';
    if (plan_json_unique(text)) value = f_parse(text);
done:
    if (file) fclose(file);
    free(text); return value;
}
static int key_compare(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
json_object *plan_canonical(json_object *value) {
    json_object *out; size_t i = 0;
    if (json_object_is_type(value, json_type_object)) {
        size_t n = (size_t)json_object_object_length(value); const char **keys = calloc(n ? n : 1, sizeof(*keys));
        if (!keys) return NULL;
        json_object_object_foreach(value, key, child) { (void)child; keys[i++] = key; }
        qsort(keys, n, sizeof(*keys), key_compare); out = json_object_new_object();
        for (i = 0; i < n; i++) json_object_object_add(out, keys[i], plan_canonical(f_field(value, keys[i])));
        free(keys); return out;
    }
    if (json_object_is_type(value, json_type_array)) {
        out = json_object_new_array();
        for (i = 0; i < json_object_array_length(value); i++) json_object_array_add(out, plan_canonical(json_object_array_get_idx(value, i)));
        return out;
    }
    return json_object_get(value);
}
int plan_digest(json_object *value, char digest[65]) {
    json_object *canonical = plan_canonical(value); int status = -1;
    /* The same bytes task_json_hash digests, hashed in this process. */
    const char *text = canonical ? json_object_to_json_string_ext(canonical, JSON_C_TO_STRING_PLAIN) : NULL;
    if (text) { f_sha256_text(text, strlen(text), digest); status = 0; }
    json_object_put(canonical); return status;
}
int plan_write_canonical(json_object *compiled, const char *output, char digest[65]) {
    json_object *canonical = plan_canonical(compiled); int status = -1;
    const char *text = canonical ? json_object_to_json_string_ext(canonical, JSON_C_TO_STRING_PLAIN) : NULL;
    if (text) {
        size_t size = strlen(text);
        f_sha256_text(text, size, digest);
        status = output && (size > PLAN_LIMIT || f_write(output, text, size, false)) ? 1 : 0;
    }
    json_object_put(canonical); return status;
}
json_object *plan_failure(const char *command, const char *code, const char *message, const char *recovery) {
    json_object *result = f_error(command, code, message);
    f_string_add(f_field(result, "error"), "recovery", recovery);
    return result;
}
void plan_error(json_object *errors, const char *path, const char *code, const char *message) {
    json_object *entry;
    if (json_object_array_length(errors) >= 128) return;
    entry = json_object_new_object(); f_string_add(entry, "path", path); f_string_add(entry, "code", code); f_string_add(entry, "message", message);
    json_object_array_add(errors, entry);
}
void plan_obligation_error(json_object *errors, const char *path, const char *code,
                          const char *message, const char *obligation,
                          const char *counterexample) {
    json_object *entry;
    if (json_object_array_length(errors) >= 128) return;
    entry = json_object_new_object();
    f_string_add(entry, "path", path); f_string_add(entry, "code", code); f_string_add(entry, "message", message);
    if (obligation) f_string_add(entry, "obligation_id", obligation);
    if (counterexample) f_string_add(entry, "counterexample", counterexample);
    json_object_array_add(errors, entry);
}
/* The length of a sequence at text that a terminal acts on instead of showing:
 * a control byte, an encoded C1 control, or a mark that reorders the line. */
static size_t unprintable(const unsigned char *text) {
    if (text[0] < 32 || text[0] == 127) return 1;
    if (text[0] == 0xC2 && text[1] >= 0x80 && text[1] < 0xA0) return 2;
    if (text[0] != 0xE2) return 0;
    if (text[1] == 0x80 && text[2] >= 0xAA && text[2] <= 0xAE) return 3;
    return text[1] == 0x81 && text[2] >= 0xA6 && text[2] <= 0xA9 ? 3 : 0;
}
void plan_clean(char *text, bool lines) {
    while (*text) {
        size_t length = unprintable((const unsigned char *)text);
        if (!length) { text++; continue; }
        if (*text == '\n' || *text == '\t' || *text == '\r') { if (*text != '\n' || !lines) *text = ' '; }
        else memset(text, '?', length);
        text += length;
    }
}
static json_object *printable_string(const char *text, bool lines) {
    char *copy = strdup(text); json_object *value;
    if (!copy) return json_object_new_string("?");
    plan_clean(copy, lines);
    value = json_object_new_string(copy); free(copy); return value;
}
/* Fields whose printing indents or prefixes every line of their text. */
static bool line_field(const char *key) {
    return !strcmp(key, "objective") || !strcmp(key, "instructions") || !strcmp(key, "questions") || !strcmp(key, "scripts");
}
static json_object *printable(json_object *value, bool lines) {
    json_object *out;
    if (json_object_is_type(value, json_type_string)) return printable_string(f_text(value), lines);
    if (json_object_is_type(value, json_type_array)) {
        out = json_object_new_array();
        for (size_t i = 0; i < json_object_array_length(value); i++) json_object_array_add(out, printable(json_object_array_get_idx(value, i), lines));
        return out;
    }
    if (!json_object_is_type(value, json_type_object)) return json_object_get(value);
    out = json_object_new_object();
    json_object_object_foreach(value, key, member) json_object_object_add(out, key, printable(member, lines || line_field(key)));
    return out;
}
json_object *plan_printable(json_object *value) { return printable(value, false); }
bool plan_text(json_object *value) { const char *s = f_text(value); return s && *s && strlen(s) <= 8192; }
bool plan_list(json_object *value, size_t minimum, size_t maximum) {
    return json_object_is_type(value, json_type_array) && json_object_array_length(value) >= minimum && json_object_array_length(value) <= maximum;
}
bool plan_id(const char *s) {
    bool separator = false;
    if (!wd_name(s)) return false;
    for (; *s; s++) {
        if (*s == '-' || *s == '_') { if (separator) return false; separator = true; }
        else separator = false;
    }
    return !separator;
}
bool plan_has(json_object *array, const char *text) {
    size_t i;
    if (!text || !json_object_is_type(array, json_type_array)) return false;
    for (i = 0; i < json_object_array_length(array); i++) {
        const char *s = f_text(json_object_array_get_idx(array, i)); if (s && !strcmp(s, text)) return true;
    }
    return false;
}
int plan_index(json_object *steps, const char *id) {
    size_t i;
    if (!id || !json_object_is_type(steps, json_type_array)) return -1;
    for (i = 0; i < json_object_array_length(steps); i++) {
        const char *s = f_string(json_object_array_get_idx(steps, i), "id"); if (s && !strcmp(s, id)) return (int)i;
    }
    return -1;
}
