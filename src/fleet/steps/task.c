#define _XOPEN_SOURCE 700
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/workflow/workflow_bindings.h"
#include "fleet/workflow/workflow_task.h"
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A step that is a task on another computer. Its records are evidence of
 * Hydra's own: no command of the user's runs here. */

#define TASK_WAITS 75
#define TASK_UNKNOWN 76
/* The exit status of the coordinator's part: the task goes on without it, or
 * what is recorded about it cannot be trusted. */
static int job(struct step *step) {
    json_object *answer = wt_execute(step->run.dir, step->id, step->attempt); const char *code = f_string(f_field(answer, "error"), "code");
    int status = json_object_get_boolean(f_field(answer, "ok")) ? 0 : 1;
    if (code && !strcmp(code, "waiting_remote")) status = TASK_WAITS;
    else if (code && (!strcmp(code, "binding_invalid") || !strcmp(code, "invalid_binding") || !strcmp(code, "result_unavailable"))) status = TASK_UNKNOWN;
    if (!answer || puts(json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN)) == EOF) status = status ? status : 1;
    json_object_put(answer);
    return status;
}
static bool clear(const struct step *step, const char *name) {
    char path[F_PATH]; struct stat entry;
    return step_file(step, name, path) && (lstat(path, &entry) || !f_remove_tree(path));
}
/* Without a dispatch, a preparation that was cut off can be made again. */
static bool prepare(struct step *step) {
    return f_record_directory(step->attempt, "remote") || (clear(step, "inputs") && clear(step, "outputs") && step_data(step, "prepare", "data-preparation.json"));
}
static bool take_result(struct step *step) {
    if (f_record_file(step->attempt, "outputs.json")) return step_data(step, "verify-output", "data-seal.json");
    return clear(step, "artifacts") && step_data(step, "seal", "data-seal.json");
}
static bool valid(struct step *step) {
    char *argv[] = {(char *)"step-check", (char *)step->run.dir, (char *)step->id, NULL};
    return !step->plan || step_answer(step, "validation-result.json", plan_cli(3, argv));
}
static const char *state_of(const struct step *step, int code) {
    bool cancelled = wdr_run_has(&step->run, "cancel-requested");
    if (code == TASK_WAITS || code == 129 || code == 130 || code == 143) return "waiting-remote";
    if (code == TASK_UNKNOWN) return "recovery-required";
    return cancelled ? "cancelled" : code ? "failed" : "succeeded";
}
static int settle(struct step *step, const char *state) {
    char event[64]; bool over = strcmp(state, "waiting-remote") != 0 && strcmp(state, "recovery-required") != 0, told;
    if (over && !f_record_put_number(step->attempt, "completed-at", (int64_t)time(NULL))) return 1;
    if (over && strcmp(state, "cancelled") && !f_record_put(step->record, "authoritative-attempt", strrchr(step->attempt, '-') + 1)) return 1;
    /* The driver may end the run as soon as it reads the state. */
    told = !f_format(event, sizeof(event), "step.%s", state) && !wdr_event(&step->run, step->id, event, "task_observation");
    return f_record_put(step->record, "state", state) && told ? 0 : 1;
}
int step_task(struct step *step) {
    char out[F_PATH], errors[F_PATH]; int code; const char *stopped = NULL;
    (void)umask(077);
    step_trap();
    if (!wb_match(step->run.dir)) stopped = "recovery-required";
    else if (!prepare(step)) stopped = "failed";
    if (stopped) return f_record_put(step->record, "state", stopped) ? 1 : 2;
    if (!step_file(step, "remote-response.json", out) || !step_file(step, "stderr", errors)) return 1;
    code = step_run(step, job, out, errors);
    if (!code && !take_result(step)) code = TASK_UNKNOWN;
    if (!code && !valid(step)) code = 1;
    return f_record_put_number(step->attempt, "exit-code", code) ? settle(step, state_of(step, code)) : 1;
}
