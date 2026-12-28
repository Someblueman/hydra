#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "hydra_text.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The goal's own criteria (done_when): what they are, whether the plan policy
 * allows their commands, and running them on a checkout of the epic's branch.
 * Hydra writes each result itself; no agent reports one. */

void epic_criteria_print(json_object *epic) {
    json_object *list = f_field(epic, "done_when");
    for (size_t i = 0; json_object_is_type(list, json_type_array) && i < json_object_array_length(list); i++) {
        json_object *item = json_object_array_get_idx(list, i); char command[1024];
        plan_argv_text(f_field(item, "run"), command, sizeof(command));
        printf("  %s: ", f_string(item, "id"));
        epic_line(f_string(item, "criterion") ? f_string(item, "criterion") : "", EPIC_CRITERION_LIMIT);
        printf("\n      runs: %s (at most %lld seconds)\n", command, (long long)epic_criterion_seconds(item));
    }
}

/* Says that the plan policy does not allow the tool of criterion i. */
static void tool_refused(json_object *errors, size_t i, const char *tool) {
    struct hydra_text text = {0};
    char path[80], *message;
    hydra_text_format(&text, "the goal's criterion exceeds the plan policy: the tool %.64s is not allowed; use only allowed tools, "
                      "or ask the user to allow it with hydra plan policy --allow-tool %.64s", tool, tool);
    message = hydra_text_take(&text);
    if (!f_format(path, sizeof(path), "done_when[%zu]", i)) plan_error(errors, path, "unauthorized", message ? message : "the tool of this criterion is not allowed");
    free(message);
}
json_object *epic_criteria_refused(json_object *epic, json_object *policy) {
    json_object *list = f_field(epic, "done_when"), *tools = f_field(f_field(policy, "envelope"), "tools"), *errors = json_object_new_array();
    size_t count = json_object_is_type(list, json_type_array) ? json_object_array_length(list) : 0;
    for (size_t i = 0; i < count; i++) {
        const char *tool = f_text(json_object_array_get_idx(f_field(json_object_array_get_idx(list, i), "run"), 0));
        if (!tool || !json_object_is_type(tools, json_type_array) || !plan_has(tools, tool)) tool_refused(errors, i, tool ? tool : "");
    }
    return epic_refused(errors);
}

/* Runs one criterion's command in the current directory. Its output goes to
 * a file of its own, so a long test log neither fills memory nor fails it. */
static bool measure(json_object *item, const char *records) {
    json_object *run = f_field(item, "run");
    size_t count = json_object_array_length(run);
    char log[F_PATH], record[F_PATH], name[EPIC_PART_LIMIT + 8], verdict[EPIC_TEXT] = "pass";
    char *argv[64 + 5] = {"sh", "-c", "exec \"$@\" > \"$0\" 2>&1", log};
    struct f_capture cap;
    unsigned seconds = (unsigned)epic_criterion_seconds(item);
    bool started;
    int cut = 0;
    if (f_format(name, sizeof(name), "%s.log", f_string(item, "id")) || f_path(log, sizeof(log), records, name) || f_path(record, sizeof(record), records, f_string(item, "id"))) return false;
    for (size_t i = 0; i < count; i++) argv[4 + i] = (char *)(uintptr_t)f_text(json_object_array_get_idx(run, i));
    argv[4 + count] = NULL;
    started = !f_run(argv, NULL, 0, seconds, &cap);
    if (f_stopped || cap.cancelled) { f_capture_free(&cap); return false; }
    if (!started) cut = f_copy(verdict, sizeof(verdict), "fail\tits command could not be started");
    else if (cap.timeout) cut = f_format(verdict, sizeof(verdict), "fail\tno answer within %u seconds", seconds);
    else if (cap.status == 127 || cap.status == 126) cut = f_copy(verdict, sizeof(verdict), "fail\tits command could not be run");
    else if (cap.status) cut = f_format(verdict, sizeof(verdict), "fail\texit %d", cap.status);
    f_capture_free(&cap);
    if (cut) return false;
    return !f_write(record, verdict, strlen(verdict), true);
}

bool epic_criteria_run(json_object *epic, const char *tree, const char *records) {
    json_object *list = f_field(epic, "done_when"); char criteria[F_PATH];
    const char *text = list ? json_object_to_json_string_ext(list, JSON_C_TO_STRING_PLAIN) : "";
    /* The results are those of these criteria: other commands for the same
     * commit, approved later, are not measured by them. */
    bool complete = json_object_is_type(list, json_type_array) && !chdir(tree) && !f_path(criteria, sizeof(criteria), records, EPIC_MEASURED_CRITERIA) && !f_write(criteria, text, strlen(text), true);
    for (size_t i = 0; complete && i < json_object_array_length(list); i++) complete = measure(json_object_array_get_idx(list, i), records);
    return complete;
}
