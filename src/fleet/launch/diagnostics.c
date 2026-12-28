#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/plan/plan.h"
#include "fleet/support/json.h"
#include <stdlib.h>
#include <string.h>

/* What an agent may have written is made safe for a terminal. */
static void print(FILE *out, const char *format, json_object *entry, const char *name) {
    const char *value = f_string(entry, name); char *text = value ? strdup(value) : NULL;
    if (text) plan_clean(text, false);
    fprintf(out, format, text ? text : "");
    free(text);
}
static void recovery(json_object *entry, FILE *out) {
    const char *value = f_string(entry, "recovery");
    if (value && *value) print(out, "    %s\n", entry, "recovery");
}
void plan_diagnostics_print(json_object *answer, FILE *out) {
    json_object *rows = f_field(f_field(answer, "data"), "diagnostics"), *error = f_field(answer, "error");
    size_t count = json_object_is_type(rows, json_type_array) ? json_object_array_length(rows) : 0;
    for (size_t i = 0; i < count; i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        print(out, "  %s: ", row, "path"); print(out, "%s\n", row, "message"); recovery(row, out);
    }
    if (count || !f_string(error, "message")) return;
    print(out, "  %s\n", error, "message"); recovery(error, out);
}
