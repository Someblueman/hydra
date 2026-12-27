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

static json_object *unreadable(void) {
    return plan_failure("epic", "epic_not_found", "there is no such epic, or its records are damaged", "see hydra epic list");
}

/* epic-criteria <epic>: one row for each criterion: its ID, the seconds its
 * command may take, the command and what has to hold. Nothing without any. */
static json_object *criteria_command(int argc, char **argv) {
    json_object *epic = argc == 2 ? plan_read(argv[1]) : NULL, *list = f_field(epic, "done_when");
    if (!epic) return unreadable();
    for (size_t i = 0; json_object_is_type(list, json_type_array) && i < json_object_array_length(list); i++) {
        json_object *item = json_object_array_get_idx(list, i);
        char command[1024], *text = strdup(f_string(item, "criterion") ? f_string(item, "criterion") : "");
        plan_argv_text(f_field(item, "run"), command, sizeof(command));
        if (text) plan_clean(text, false);
        printf("%s\t%lld\t%s\t%s\n", f_string(item, "id"), (long long)epic_criterion_seconds(item), command, text ? text : "");
        free(text);
    }
    json_object_put(epic);
    return NULL;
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
/* epic-tools <epic> <policy.json>: refuses criteria whose command the
 * project's plan policy does not allow, as it would for a plan's step. */
static json_object *tools_command(int argc, char **argv) {
    json_object *epic = argc == 3 ? plan_read(argv[1]) : NULL, *policy = argc == 3 ? plan_read(argv[2]) : NULL;
    json_object *list = f_field(epic, "done_when"), *tools = f_field(f_field(policy, "envelope"), "tools"), *errors, *result, *data;
    size_t count = json_object_is_type(list, json_type_array) ? json_object_array_length(list) : 0;
    if (!epic || !json_object_is_type(tools, json_type_array)) { json_object_put(epic); json_object_put(policy); return unreadable(); }
    errors = json_object_new_array();
    for (size_t i = 0; i < count; i++) {
        const char *tool = f_text(json_object_array_get_idx(f_field(json_object_array_get_idx(list, i), "run"), 0));
        if (!tool || !plan_has(tools, tool)) tool_refused(errors, i, tool ? tool : "");
    }
    json_object_put(epic); json_object_put(policy);
    if (!json_object_array_length(errors)) { json_object_put(errors); return NULL; }
    result = plan_failure("epic", "invalid_epic", "the epic cannot be used; see data.diagnostics", "fix each listed problem and publish it again");
    data = json_object_new_object();
    json_object_object_add(data, "diagnostics", errors);
    json_object_object_add(result, "data", data);
    return result;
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
    printf("%s\t%s\n", f_string(item, "id"), verdict);
    fflush(stdout);
    return !f_write(record, verdict, strlen(verdict), true);
}

/* epic-measure <epic> <tree> <records>: runs every criterion's command in
 * tree, a checkout of the commit measured, and writes records/<id> ("pass",
 * or "fail" and why), records/<id>.log and, first, the criteria measured.
 * Fails unless all of them ran. */
static json_object *measure_command(int argc, char **argv) {
    json_object *epic = argc == 4 ? plan_read(argv[1]) : NULL, *list = f_field(epic, "done_when");
    char criteria[F_PATH];
    const char *text = list ? json_object_to_json_string_ext(list, JSON_C_TO_STRING_PLAIN) : "";
    bool complete = epic && json_object_is_type(list, json_type_array) && argv[3][0] == '/' && !chdir(argv[2]);
    /* The results are those of these criteria: other commands for the same
     * commit, approved later, are not measured by them. */
    complete = complete && !f_path(criteria, sizeof(criteria), argv[3], EPIC_MEASURED_CRITERIA) && !f_write(criteria, text, strlen(text), true);
    for (size_t i = 0; complete && i < json_object_array_length(list); i++) complete = measure(json_object_array_get_idx(list, i), argv[3]);
    json_object_put(epic);
    return complete ? NULL : plan_failure("epic", "not_measured", "the goal's criteria could not all be run", "run hydra epic measure");
}

json_object *epic_goal_cli(int argc, char **argv) {
    if (!strcmp(argv[0], "epic-criteria")) return criteria_command(argc, argv);
    if (!strcmp(argv[0], "epic-tools")) return tools_command(argc, argv);
    return measure_command(argc, argv);
}
