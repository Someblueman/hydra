#include "fleet/support/answer.h"
#include "hydra_text.h"
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void f_print_json(const char *text) {
    json_object *value = json_object_new_string(text);
    fputs(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN | JSON_C_TO_STRING_NOSLASHESCAPE), stdout);
    json_object_put(value);
}
void f_print_json_or_null(const char *text) { if (*text) f_print_json(text); else fputs("null", stdout); }
int f_refuse(bool json, const char *command, const char *code, const char *message, const char *recovery) {
    if (!json) { fprintf(stderr, "Error: %s\nNext: %s\n", message, recovery); return 1; }
    printf("{\"schema_version\":1,\"ok\":false,\"command\":\"%s\",\"error\":{\"code\":\"%s\",\"message\":", command, code);
    f_print_json(message); fputs(",\"recovery\":", stdout); f_print_json(recovery); fputs("}}\n", stdout);
    return 1;
}
bool f_json_requested(int argc, char **argv) {
    for (int i = 0; i < argc && strcmp(argv[i], "--"); i++) if (!strcmp(argv[i], "-j") || !strcmp(argv[i], "--json")) return true;
    return false;
}
int f_refuse_argument(bool json, const char *command, const char *argument, const char *recovery) {
    struct hydra_text text = {0}; char *message;
    hydra_text_format(&text, "%s '%s'", argument[0] == '-' ? "Unknown option" : "Unexpected argument", argument);
    message = hydra_text_take(&text);
    (void)f_refuse(json, command, "invalid_input", message ? message : "Unknown argument", recovery);
    free(message);
    return 1;
}
