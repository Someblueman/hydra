#include "fleet/runs/runs.h"
#include "fleet/steps/steps.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/workflow/run_status.h"
#include "fleet/workflow/workflow_task.h"
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define HELP "run hydra workflow --help"

static bool find(const struct f_caller *caller, const char *id, char directory[F_PATH]) {
    char runs[F_PATH];
    if (!f_id(id)) return f_say_no(caller, "invalid_run_id", "use a run ID reported by hydra workflow run", "invalid workflow run ID: %s", id);
    if (!run_status_runs(runs, caller->command, caller->json)) return false;
    return (f_record_directory(runs, id) && !f_path(directory, F_PATH, runs, id)) || f_say_no(caller, "run_not_found", "use a recorded run ID", "workflow run not found: %s", id);
}

/* --- cancel --- */

static bool goes_on(const char *directory) {
    char state[32];
    f_record_copy(directory, "state", state, sizeof(state));
    return !strcmp(state, "running") || !strcmp(state, "waiting-approval") || !strcmp(state, "waiting-remote");
}
/* Drives the run in a process of its own, which records the end. The signals
 * of a terminal reach it too; this process waits for what it makes of them. */
static void drive_aside(const struct f_caller *caller, const char *directory) {
    pid_t driver; int status;
    (void)fflush(stdout);
    if ((driver = fork()) < 0) return;
    if (!driver) { status = run_drive(caller, directory); (void)fflush(stdout); _exit(status); }
    (void)signal(SIGHUP, SIG_IGN); (void)signal(SIGINT, SIG_IGN); (void)signal(SIGTERM, SIG_IGN);
    while (waitpid(driver, &status, 0) < 0 && errno == EINTR) {}
}
#define CANCEL_SECONDS 7
static void stop(const struct f_caller *caller, const char *directory) {
    long owner = f_record_is(directory, "state", "running") && run_owner_active(directory) ? (long)f_record_number(directory, "owner-pid") : 0;
    if (owner > 1) (void)kill((pid_t)owner, SIGTERM);
    else drive_aside(caller, directory);
    for (long until = f_milliseconds() + CANCEL_SECONDS * 1000L; f_record_is(directory, "state", "running") && f_milliseconds() < until;) f_pause(100);
}
/* Prints the processes that outlived the cancellation, if any. */
static bool left_behind(const char *directory) {
    char path[F_PATH], *rest = NULL, *text = f_path(path, sizeof(path), directory, "residual-children.tsv") ? NULL : f_read(path, F_LIMIT); bool any = text && *text;
    for (char *line = any ? strtok_r(text, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) printf("  remaining child: %s\n", line);
    free(text);
    return any;
}
static int cancel(const struct f_caller *caller, const char *directory, const char *id) {
    char state[32];
    f_record_copy(directory, "state", state, sizeof(state));
    if (!goes_on(directory)) {
        struct hydra_text next = {0}; char *recovery;
        hydra_text_format(&next, "inspect it with hydra workflow status %s", id); recovery = hydra_text_take(&next);
        (void)f_say_no(caller, "not_running", recovery ? recovery : HELP, "workflow run is already terminal: %s", state);
        free(recovery);
        return 1;
    }
    if (!f_record_put_number(directory, "cancel-requested", (int64_t)time(NULL))) return f_say_failed(caller) ? 0 : 1;
    (void)run_event(directory, "run.cancel_requested", "");
    stop(caller, directory);
    f_record_copy(directory, "state", state, sizeof(state));
    printf("Workflow %s: %s\n", id, state);
    return !left_behind(directory) && !strcmp(state, "cancelled") ? 0 : 1;
}

/* --- the command --- */

static int start(const struct f_caller *caller, const char *reference) {
    char file[F_PATH];
    return definition_find(caller, reference, file) && definition_trusted(caller, file) ? run_start(caller, file, NULL) : 1;
}
static int replay(const char *directory) {
    char *argv[] = {(char *)"replay", (char *)directory, NULL}; json_object *answer = wt_cli(2, argv); int status = f_emit(answer);
    json_object_put(answer);
    return status;
}
static int about_run(const struct f_caller *caller, const char *action, const char *id) {
    char directory[F_PATH];
    if (!find(caller, id, directory)) return 1;
    if (!strcmp(action, "resume")) return run_resume(caller, directory);
    return !strcmp(action, "cancel") ? cancel(caller, directory, id) : replay(directory);
}
int run_command(int argc, char **argv) {
    static const char *const needs[][2] = {{"run", "run requires exactly one workflow ID or path"}, {"resume", "resume requires a run ID"}, {"cancel", "cancel requires a run ID"}, {"replay", "replay requires a valid run ID"}};
    struct f_caller caller = {.command = "workflow", .json = f_wants_json(argc, argv)};
    if (argc && !strcmp(argv[0], "plan")) return run_plan_command(argc - 1, argv + 1);
    if (argc == 4 && !strcmp(argv[0], "ignored-left")) { (void)step_ignored_left(argv[1], argv[2], argv[3], NULL, 0); return 0; }
    for (size_t i = 0; argc && i < sizeof(needs) / sizeof(needs[0]); i++) {
        if (strcmp(argv[0], needs[i][0])) continue;
        if (argc != 2) return f_say_no(&caller, "invalid_arguments", HELP, "%s", needs[i][1]) ? 0 : 1;
        return i ? about_run(&caller, argv[0], argv[1]) : start(&caller, argv[1]);
    }
    return 2;
}
