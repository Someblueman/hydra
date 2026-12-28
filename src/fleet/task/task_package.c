#include "fleet/task/task.h"
#include <stdlib.h>
#include <string.h>

/* A package is nearly all source bundle: megabytes of hexadecimal text for a
 * specification of a few hundred bytes. task_prepare writes the specification
 * first and its digest last, so both can be read without what is between. */
#define LEAD "{\"schema_version\":1,\"spec\":"
#define LEAD_LIMIT (65536U + sizeof(LEAD) + 2U)

/* The length of the JSON object at text, or 0 when it does not end there. */
static size_t object_length(const char *text) {
    size_t i, depth = 0; bool quoted = false;
    for (i = 0; text[i]; i++) {
        if (quoted) {
            if (text[i] == '"') quoted = false;
            else if (text[i] == '\\' && text[i + 1]) i++;
        } else if (text[i] == '"') quoted = true;
        else if (text[i] == '{') depth++;
        else if (text[i] == '}' && --depth == 0) return i + 1;
        else if (!depth) return 0;
    }
    return 0;
}
/* The end of the package names the digest of its specification. */
static bool ends_with_digest(FILE *file, const char *digest) {
    char expected[128], actual[128]; size_t length; long size;
    if (f_format(expected, sizeof(expected), ",\"spec_sha256\":\"%s\"}", digest)) return false;
    length = strlen(expected);
    return !fseek(file, 0, SEEK_END) && (size = ftell(file)) >= (long)length && size <= (long)TASK_PACKAGE_LIMIT &&
        !fseek(file, -(long)length, SEEK_END) && fread(actual, 1, length, file) == length && !memcmp(actual, expected, length);
}
json_object *task_package_spec(const char *path, const char *digest) {
    const size_t lead = sizeof(LEAD) - 1; char *text = NULL, actual[65]; size_t size = 0, length;
    json_object *input = NULL, *spec = NULL; FILE *file = task_hex(digest, 64) ? fopen(path, "rb") : NULL;
    if (file && (text = malloc(LEAD_LIMIT + 1))) size = fread(text, 1, LEAD_LIMIT, file);
    if (text) text[size] = '\0';
    if (size > lead && !strncmp(text, LEAD, lead) && ends_with_digest(file, digest) && (length = object_length(text + lead)) && text[lead + length] == ',') {
        text[lead + length] = '\0'; input = f_parse(text + lead); spec = task_spec(input, true);
    }
    if (spec && (task_json_hash(spec, actual) || strcmp(actual, digest))) { json_object_put(spec); spec = NULL; }
    if (file) fclose(file);
    json_object_put(input); free(text);
    return spec;
}
