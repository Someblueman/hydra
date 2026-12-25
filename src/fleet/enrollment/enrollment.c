#include "fleet/enrollment/enrollment.h"
#include "fleet/discovery/discovery.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/task/task.h"
#include <stdlib.h>
#include <string.h>

bool enrollment_path(const char *path) { return path && path[0] == '/' && hd_text(path, F_PATH); }
bool enrollment_digest(const char *value) { return task_hex(value, 64); }
/* f_write stages, replaces and syncs the directory of path. */
int enrollment_write(const char *path, json_object *value, bool replace) {
    const char *text = json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN);
    return f_write(path, text, strlen(text), replace) ? -1 : 0;
}
/* The digest of exactly the bytes enrollment_write stores for value: its
 * plain serialisation, no trailing newline. Records carry this digest and
 * hosts compare it (enrollment_file_matches reads it back from the file),
 * so the two functions must keep serialising alike. */
int enrollment_hash(json_object *value, char hash[65]) {
    const char *text = json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN);
    if (!text) return -1;
    f_sha256_text(text, strlen(text), hash);
    return 0;
}
bool enrollment_intent_valid(json_object *intent) {
    char actual[65]; const char *digest = f_string(intent, "intent_sha256");
    json_object *hosts = f_field(intent, "hosts"), *copy = NULL; bool valid;
    if (!enrollment_digest(digest) || !f_number_is(intent, "schema_version", 2) || !json_object_is_type(hosts, json_type_array) ||
        !json_object_array_length(hosts) || json_object_array_length(hosts) > ENROLL_HOSTS) return false;
    if (json_object_deep_copy(intent, &copy, NULL)) return false;
    json_object_object_del(copy, "intent_sha256");
    valid = !enrollment_hash(copy, actual) && !strcmp(actual, digest);
    json_object_put(copy); return valid;
}
bool enrollment_file_matches(const char *path, const char *hash) {
    char actual[65];
    return enrollment_path(path) && enrollment_digest(hash) && !f_hash(path, actual) && !strcmp(actual, hash);
}
static bool option_value(struct enrollment_options *options, const char *key, const char *value) {
    const struct { const char *key; const char **slot; } fields[] = {
        {"--input", &options->input}, {"--output", &options->output}, {"--project", &options->project},
        {"--package", &options->package}, {"--sha256", &options->sha256}, {"--prefix", &options->prefix},
        {"--alias", &options->alias}, {"--confirm", &options->confirm}
    };
    size_t i;
    for (i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (strcmp(key, fields[i].key)) continue;
        if (*fields[i].slot) return false;
        *fields[i].slot = value; return true;
    }
    if (!strcmp(key, "--candidate") && options->count < ENROLL_HOSTS) {
        options->candidates[options->count++] = value; return true;
    }
    if (!strcmp(key, "--timeout")) {
        char *end; unsigned long seconds = strtoul(value, &end, 10);
        if (!*value || *end || seconds < 1 || seconds > 300) return false;
        options->seconds = (unsigned)seconds; return true;
    }
    return false;
}
json_object *enrollment_cli(int argc, char **argv) {
    struct enrollment_options options = {.seconds = 30}; int i;
    if (!argc) return f_error("fleet-enrollment", "invalid_input", "use enroll review|apply|status");
    for (i = 1; i < argc; i += 2) {
        /* Output is always the JSON envelope; --json is accepted as on discover. */
        if (!strcmp(argv[i], "--json")) { i--; continue; }
        if (i + 1 >= argc || !option_value(&options, argv[i], argv[i + 1]))
            return f_error("fleet-enrollment", "invalid_input", "invalid, repeated, or missing option; select at most 100 candidates");
    }
    if (!strcmp(argv[0], "review")) return enrollment_review(&options);
    if (!strcmp(argv[0], "apply")) return enrollment_apply(&options);
    if (!strcmp(argv[0], "status")) return enrollment_status(&options);
    return f_error("fleet-enrollment", "invalid_input", "use enroll review|apply|status");
}
