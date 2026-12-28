#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_rounds.h"
#include "fleet/review_result.h"
#include "fleet/task/task.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The short planning flow's native helpers: checking a draft against the
 * project policy, and the result review as text.
 * Each borrows argv and returns caller-owned JSON, or prints and returns NULL. */

static json_object *check_result(json_object *errors, const char *id) {
    json_object *data = json_object_new_object(), *result;
    json_object_object_add(data, "diagnostics", json_object_get(errors));
    if (id) f_string_add(data, "plan", id);
    result = f_success("workflow plan check", data);
    json_object_object_add(result, "ok", json_object_new_boolean(json_object_array_length(errors) == 0));
    if (json_object_array_length(errors)) {
        json_object *error = json_object_new_object();
        f_string_add(error, "code", "invalid_plan");
        f_string_add(error, "message", "the plan does not pass the plan policy; see data.diagnostics");
        f_string_add(error, "recovery", "fix each listed problem in the draft and publish it again");
        json_object_object_add(result, "error", error);
    }
    return result;
}

/* check <draft> <policy> [--assets-dir <dir>]: the shape, policy, graph and
 * asset checks of validation, without binding a source checkout. */
json_object *plan_check_cli(int argc, char **argv) {
    json_object *draft = plan_read(argv[1]), *policy = plan_read(argv[2]), *errors = json_object_new_array();
    json_object *lowered = NULL, *assets = NULL, *result;
    const char *directory = argc == 5 && !strcmp(argv[3], "--assets-dir") ? argv[4] : NULL;
    if (argc != 3 && !directory) plan_error(errors, "$", "invalid_arguments", "use check <draft.json> <policy.json> [--assets-dir <dir>]");
    else if (!draft || !policy) plan_error(errors, "$", "invalid_json", "expected bounded UTF-8 JSON objects without duplicate members");
    else if ((lowered = plan_lowered(draft, policy, errors))) {
        assets = plan_assets_load(lowered, directory, errors);
        if (!json_object_array_length(errors)) (void)plan_validate(lowered, policy, errors);
    }
    result = check_result(errors, f_string(lowered, "id"));
    json_object_put(assets); json_object_put(lowered); json_object_put(draft); json_object_put(policy); json_object_put(errors);
    return result;
}

/* detach <stdin-file> <program> [<argument>...]: starts program in a session
 * of its own, with stdin read from the file and stdout and stderr on
 * /dev/null and hangups ignored, and prints its PID. A terminal that closes
 * afterwards cannot signal it, as it would a background job of the shell that
 * started it (whose native helpers would then stop mid-step). */
json_object *plan_detach_cli(int argc, char **argv) {
    int input = argc >= 3 ? open(argv[1], O_RDONLY | O_NOFOLLOW) : -1;
    pid_t pid;
    if (input < 0) return plan_failure("workflow plan detach", "invalid_arguments", "use detach <stdin-file> <program> [<argument>...] with a readable file", "run hydra plan approve");
    pid = f_detach(NULL, input, argv + 2);
    close(input);
    if (pid < 0) return plan_failure("workflow plan detach", "spawn_failed", "could not start the detached process", "check the process limit, then approve again");
    printf("%ld\n", (long)pid);
    return NULL;
}

json_object *plan_verified_commit(const char *run, const char *branch, char commit[65], char id[65]) {
    char path[F_PATH], *state = f_path(path, sizeof(path), run, "state") ? NULL : f_read(path, 64);
    json_object *delivery = NULL, *compiled = NULL, *result = NULL;
    int bound = -1;
    if (state && !strcmp(state, "succeeded\n")) delivery = plan_delivery(run);
    if (delivery && !f_path(path, sizeof(path), run, "compiled.json")) compiled = plan_read(path);
    if (compiled) bound = plan_head_commit(run, f_field(compiled, "plan"), branch, commit);
    if (!delivery)
        result = plan_failure("workflow plan verified-commit", "not_verified", "the run did not succeed with a verified result", "review it with hydra plan review; only a verified result can be landed");
    else if (bound == -2)
        result = plan_failure("workflow plan verified-commit", "checks_elsewhere", "a command on this branch ran on another commit than the agent step left, or a check ran on uncommitted changes", "run the plan again; its checks must run on the committed result");
    else if (bound == -3)
        result = plan_failure("workflow plan verified-commit", "unchecked_commit", "no check of this run covers the last agent step's commit on this branch", "land the branch whose commit a check examined, or run a plan that checks this one");
    else if (bound || f_copy(id, 65, f_string(f_field(compiled, "plan"), "id")))
        result = plan_failure("workflow plan verified-commit", "no_commit", "no agent step of this run committed on that branch", "land the branch a plan's agent step worked on");
    free(state); json_object_put(delivery); json_object_put(compiled);
    return result;
}
/* verified-commit <run-dir> <branch>: "commit<TAB>plan-id" */
json_object *plan_verified_commit_cli(int argc, char **argv) {
    char commit[65], id[65]; json_object *result;
    if (argc != 3) return plan_failure("workflow plan verified-commit", "invalid_arguments", "use verified-commit <run-dir> <branch>", "run hydra land <worker>");
    if (!(result = plan_verified_commit(argv[1], argv[2], commit, id))) printf("%s\t%s\n", commit, id);
    return result;
}

static void print_line(void *context, const char *line) {
    char *text = strdup(line);
    (void)context;
    if (!text) return;
    plan_clean(text, false); puts(text); free(text);
}

/* review-text <run-dir> <project-dir> [--json]: the result review of a plan run. */
json_object *plan_review_text_cli(int argc, char **argv) {
    json_object *delivery = NULL, *result;
    char path[F_PATH], *state = NULL;
    bool json = argc == 4 && !strcmp(argv[3], "--json");
    if (argc != 3 && !json) return plan_failure("workflow plan review", "invalid_arguments", "use review-text <run-dir> <project-dir> [--json]", "run hydra plan review");
    if (!f_path(path, sizeof(path), argv[1], "state")) state = f_read(path, 64);
    if (state && !strcmp(state, "succeeded\n")) delivery = plan_delivery(argv[1]);
    free(state);
    result = review_result(argv[1], argv[2], delivery);
    json_object_put(delivery);
    if (!result) return plan_failure("workflow plan review", "not_a_plan_run", "this run has no accepted compiled plan", "name a run that hydra plan approve started");
    if (json) return f_success("workflow plan review", result);
    review_result_text(result, print_line, NULL);
    json_object_put(result);
    return NULL;
}
