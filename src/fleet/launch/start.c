#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define START_SECONDS 120
#define LOOK_MS 100

static json_object *problem(const char *code, const char *message, const char *recovery) { return plan_failure("plan", code, message, recovery); }
static json_object *why(const struct launch *launch) {
    char *line = f_record_text(launch->directory, "failure"), *message = line ? strchr(line, '\t') : NULL, *next = message ? strchr(message + 1, '\t') : NULL, *text;
    struct hydra_text whole = {0}; json_object *answer;
    if (next) *next++ = '\0';
    hydra_text_format(&whole, "the plan did not start: %s", message ? message + 1 : ""); text = hydra_text_take(&whole);
    answer = problem("launch_failed", text ? text : "the plan did not start", next && strcmp(next, "-") ? next : "approve it again once the cause is fixed");
    free(text); free(line);
    return answer;
}
static json_object *follow(const struct launch *launch, char run[64]) {
    char state[32];
    for (long until = f_milliseconds() + START_SECONDS * 1000L; f_milliseconds() < until && !f_stopped; f_pause(LOOK_MS)) {
        launch_state(launch, state); launch_run(launch, run);
        if (*run) return NULL;
        if (!strcmp(state, "failed") || !strcmp(state, "finished")) return why(launch);
    }
    return problem("launch_unconfirmed", "the plan was approved but its run has not started yet", "follow it with hydra plan status");
}
/* An earlier launch of the same plan that failed goes out of the way first: its
 * state would be taken for that of the new one. */
static json_object *begun(const struct launch *launch) {
    char state[32], run[64], message[128];
    launch_state(launch, state); launch_run(launch, run);
    if (*run) {
        const char *text = f_format(message, sizeof(message), "this revision already ran as %s", run) ? "this revision already ran" : message;
        return problem("already_run", text, "review it with hydra plan review; to run the plan again, ask the agent to publish a new revision");
    }
    if (!strcmp(state, "absent") || launch_move_aside(launch)) return NULL;
    return problem("launch_in_progress", "this revision is already being launched", "follow it with hydra plan status");
}
json_object *launch_start(const struct launch_wish *wish, char run[64]) {
    struct launch launch; json_object *refused; int input; pid_t owner;
    char *argv[] = {(char *)f_hydra, (char *)"workflow", (char *)"plan", (char *)"--workspace-owner", (char *)wish->digest, (char *)wish->head, (char *)wish->instance, NULL};
    if (!launch_find(&launch, wish->digest)) return problem("not_initialized", "Hydra project identity is unavailable", "run hydra init");
    if ((refused = begun(&launch))) return refused;
    if (setenv("HYDRA_PLAN_ALLOW_AGENT", "1", 1) || (input = open(wish->compiled, O_RDONLY | O_NOFOLLOW | O_CLOEXEC)) < 0) return problem("launch_failed", "the plan could not be started", "approve it again");
    owner = f_detach(wish->root, input, argv);
    close(input);
    return owner > 0 ? follow(&launch, run) : problem("launch_failed", "the plan could not be started", "approve it again");
}
bool launch_begin(const struct launch_wish *wish, char run[64]) {
    json_object *refused = launch_start(wish, run), *error = f_field(refused, "error");
    if (!refused) return true;
    (void)f_refuse(false, "plan", f_string(error, "code"), f_string(error, "message"), f_string(error, "recovery"));
    json_object_put(refused);
    return false;
}
/* start <digest> <compiled.json> <root> [<head-id> <instance-id>]: the run's ID */
static int start(int argc, char **argv) {
    struct launch_wish wish; char run[64];
    if (argc != 3 && argc != 5) return 2;
    wish = (struct launch_wish){argv[0], argv[1], argv[2], argc == 5 ? argv[3] : NULL, argc == 5 ? argv[4] : NULL};
    if (!launch_begin(&wish, run)) return 1;
    puts(run);
    return 0;
}
int launch_command(int argc, char **argv) {
    if (argc && !strcmp(argv[0], "owner")) return launch_owner(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "start")) return start(argc - 1, argv + 1);
    if (argc == 2 && !strcmp(argv[0], "status")) return launch_print(argv[1]);
    return 2;
}
