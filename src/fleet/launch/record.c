#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/task/task.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_BYTES (16U * 1024U * 1024U)
#define REASON_BYTES 400U

bool launch_find(struct launch *launch, const char *digest) {
    char records[F_PATH], project[64];
    return task_hex(digest, 64) && f_project_directory(records, project) && !f_copy(launch->digest, sizeof(launch->digest), digest) &&
        !f_format(launch->directory, sizeof(launch->directory), "%s/workflows/launches/%s", records, digest);
}
void launch_state(const struct launch *launch, char state[32]) {
    f_record_copy(launch->directory, "state", state, 32);
    if (!*state && f_copy(state, 32, f_record_directory(launch->directory, ".") ? "unknown" : "absent")) *state = '\0';
}
void launch_run(const struct launch *launch, char run[64]) { f_record_copy(launch->directory, "run-id", run, 64); }
int launch_print(const char *digest) {
    struct launch launch; char state[32], run[64], code[32], *failure;
    if (!task_hex(digest, 64)) return 2;
    if (!launch_find(&launch, digest)) return 1;
    launch_state(&launch, state); launch_run(&launch, run); f_record_copy(launch.directory, "exit-code", code, sizeof(code));
    printf("HYDRA_PLAN_LAUNCH\t1\nL\t%s\t%s\t%s\t%s\n", digest, state, *run ? run : "-", *code ? code : "-");
    /* A launch that ended without a run also says why. */
    failure = *run ? NULL : f_record_text(launch.directory, "failure");
    if (failure && *failure) printf("F\t%s\n", failure);
    free(failure);
    return 0;
}

/* --- why it failed --- */

struct reason { char *code, *message, *recovery; };
static void take(char **field, const char *value) { free(*field); *field = strdup(value && *value ? value : "-"); }
static void take_all(struct reason *reason, const char *code, const char *message, const char *recovery) {
    take(&reason->code, code); take(&reason->message, message); take(&reason->recovery, recovery);
}
/* The first problem says more than that there are problems. */
static bool from_answer(struct reason *reason, const char *line) {
    json_object *answer = strncmp(line, "{\"schema_version\":1,\"ok\":false,", 31) ? NULL : f_parse(line), *error = f_field(answer, "error");
    json_object *rows = f_field(f_field(answer, "data"), "diagnostics"), *first = json_object_is_type(rows, json_type_array) ? json_object_array_get_idx(rows, 0) : NULL;
    json_object *from = first ? first : error; const char *recovery = f_string(from, "recovery"); bool found = answer != NULL;
    if (found) take_all(reason, f_string(from, "code"), f_string(from, "message"), recovery ? recovery : f_string(error, "recovery"));
    json_object_put(answer);
    return found;
}
static void put_field(struct hydra_text *out, char *value, const char *end) {
    size_t length = strlen(value);
    for (char *at = value; *at; at++) if (iscntrl((unsigned char)*at)) *at = ' ';
    if (length > REASON_BYTES) {
        for (length = REASON_BYTES; length && ((unsigned char)value[length] & 0xC0U) == 0x80U; length--) {}
        value[length] = '\0';
    }
    hydra_text_add(out, value); hydra_text_add(out, end);
}
static void save(const struct launch *launch, struct reason *reason) {
    struct hydra_text text = {0}; char *line;
    put_field(&text, reason->code, "\t"); put_field(&text, reason->message, "\t"); put_field(&text, reason->recovery, "");
    line = hydra_text_take(&text);
    if (line && !f_record_put(launch->directory, "failure", line)) fputs("the reason could not be saved\n", stderr);
    free(line);
}
static void forget(struct reason *reason) { free(reason->code); free(reason->message); free(reason->recovery); }
static bool complete(const struct reason *reason) { return reason->code && reason->message && reason->recovery; }
/* The last answer in the log counts, else the last "Error:" and its "Next:",
 * else the last line. */
void launch_explain(const struct launch *launch) {
    struct reason answer = {0}, error = {0}, last = {0}; char path[F_PATH], *text, *rest = NULL;
    if (f_record_has(launch->directory, "run-id") || f_path(path, sizeof(path), launch->directory, "owner.log") || !(text = f_read(path, LOG_BYTES))) return;
    for (char *line = strtok_r(text, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        if (from_answer(&answer, line)) continue;
        if (!strncmp(line, "Error: ", 7)) take_all(&error, "-", line + 7, "-");
        else if (!strncmp(line, "Next: ", 6)) take(&error.recovery, line + 6);
        else if (line[strspn(line, " \t\r")]) take_all(&last, "-", line, "-");
    }
    if (complete(&answer)) save(launch, &answer);
    else if (complete(&error)) save(launch, &error);
    else if (complete(&last)) save(launch, &last);
    forget(&answer); forget(&error); forget(&last);
    free(text);
}

/* --- one launch for each plan --- */

bool launch_move_aside(const struct launch *launch) {
    char state[32], code[32], aside[F_PATH], place[F_PATH];
    if (f_record_has(launch->directory, "run-id")) return false;
    launch_state(launch, state); f_record_copy(launch->directory, "exit-code", code, sizeof(code));
    if (strcmp(state, "failed") && (strcmp(state, "finished") || !strcmp(code, "0"))) return false;
    return !f_format(aside, sizeof(aside), "%s.failed-XXXXXX", launch->directory) && mkdtemp(aside) && !f_path(place, sizeof(place), aside, "launch") &&
        !rename(launch->directory, place);
}
bool launch_make(const struct launch *launch) {
    char all[F_PATH]; char *end;
    if (f_copy(all, sizeof(all), launch->directory) || !(end = strrchr(all, '/'))) return false;
    *end = '\0';
    return !f_mkdirs(all) && (!mkdir(launch->directory, 0700) || (launch_move_aside(launch) && !mkdir(launch->directory, 0700)));
}
