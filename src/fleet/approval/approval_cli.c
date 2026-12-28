#include "fleet/approval/approval.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define HELP "run hydra workflow --help"

/* --- requests --- */

static int visible(const struct dirent *entry) { return entry->d_name[0] != '.'; }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
static void print_field(const char *before, const char *directory, const char *name) {
    char *value = f_record_text(directory, name);
    fputs(before, stdout); f_print_json(value ? value : "");
    free(value);
}
static void print_request_json(const struct approval_request *request, const char *step, const char *evidence) {
    fputs("{\"request_id\":", stdout); f_print_json(request->id);
    fputs(",\"step_id\":", stdout); f_print_json(step);
    print_field(",\"state\":", request->directory, "state");
    print_field(",\"binding\":", request->directory, "binding-hash");
    printf(",\"expires_at\":%lld", (long long)request->expires);
    print_field(",\"message\":", request->directory, "message");
    fputs(",\"evidence_path\":", stdout); f_print_json(evidence);
    print_field(",\"decision\":", request->directory, "decision/action");
    print_field(",\"commit\":", request->directory, "commit");
    putchar('}');
}
static bool print_request(const struct f_caller *caller, const struct approval_run *run, const char *step, bool *first) {
    char directory[F_PATH], id[64], evidence[F_PATH], state[64]; struct approval_request request;
    if (!approval_step(run, step, directory) || !f_record_has(directory, "request-id")) return true;
    f_record_copy(directory, "request-id", id, sizeof(id));
    if (!approval_load(run, id, &request) || f_path(evidence, sizeof(evidence), request.directory, "binding.tsv")) return false;
    if (caller->json) {
        if (!*first) putchar(',');
        print_request_json(&request, step, evidence);
    } else {
        f_record_copy(request.directory, "state", state, sizeof(state));
        printf("%s [%s]: %s; binding=%s; evidence=%s\n", request.id, step, state, request.digest, evidence);
    }
    *first = false;
    return true;
}
static int requests(const struct f_caller *caller, const struct approval_run *run) {
    char steps[F_PATH]; struct dirent **entries = NULL; bool first = true, done = !f_path(steps, sizeof(steps), run->directory, "steps"); int count = done ? scandir(steps, &entries, visible, by_name) : 0;
    if (caller->json) { f_say_data(caller, "requests"); fputs("{\"requests\":[", stdout); }
    for (int i = 0; i < count; i++) {
        done = done && print_request(caller, run, entries[i]->d_name, &first);
        free(entries[i]);
    }
    free(entries);
    if (caller->json) puts("]}}");
    return done ? 0 : 1;
}

/* --- decide --- */

static int decide(const struct f_caller *caller, struct approval_run *run, const char *name, char **argv, const char *by) {
    struct approval_request request;
    if (!f_by_user(caller, "answer a run's question", "answer it from your own terminal or in the control centre's Inbox")) return 1;
    if (!approval_answer(run, argv[0], argv[1], by)) {
        /* A plan asks again about what changed by itself. */
        if (approval_load(run, argv[0], &request)) (void)approval_wake(run);
        (void)f_say_no(caller, "stale_approval", "inspect requests; resume to refresh changed evidence before deciding", "request is unavailable, expired, changed, or already decided differently");
        return 1;
    }
    if (!f_record_has(run->directory, "compiled.json")) printf("Decision recorded for %s; explicitly resume %s to continue.\n", argv[0], name);
    else if (approval_wake(run)) printf("Decision recorded for %s; run %s takes it up now.\n", argv[0], name);
    else printf("Decision recorded for %s, but run %s could not be continued; resume it with hydra workflow resume %s.\n", argv[0], name, name);
    return 0;
}

static bool find_run(struct f_caller *caller, const char *name, char directory[F_PATH]) {
    if (!f_valid_id(name, "run_")) return f_say_no(caller, "invalid_arguments", HELP, "a valid run ID is required");
    if (!f_caller_project(caller)) return false;
    return (!f_format(directory, F_PATH, "%s/workflows/runs/%s", caller->records, name) && wdr_is_dir(directory)) ||
        f_say_no(caller, "run_not_found", "use a recorded run ID", "workflow run not found");
}
static bool asks_json(int argc, char **argv) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], "--json") || !strcmp(argv[i], "-j")) return true;
    return false;
}
int workflow_answers_command(int argc, char **argv) {
    struct f_caller caller = {.command = "workflow", .json = asks_json(argc, argv)}; struct approval_run run; char directory[F_PATH];
    bool list = argc && !strcmp(argv[0], "requests");
    if (!find_run(&caller, argc > 1 ? argv[1] : "", directory)) return 1;
    approval_open(&run, directory);
    if (list && (argc == 2 || (argc == 3 && !strcmp(argv[2], "--json")))) return requests(&caller, &run);
    if (list) {
        (void)f_say_no(&caller, "invalid_input", HELP, "requests takes a run ID and optionally --json");
        return 1;
    }
    if (argc == 4 || (argc == 6 && !strcmp(argv[4], "--by"))) return decide(&caller, &run, argv[1], argv + 2, argc == 6 ? argv[5] : "");
    (void)f_say_no(&caller, "invalid_arguments", HELP, "decide requires a request ID and approve or reject");
    return 1;
}
int approval_command(int argc, char **argv) {
    struct approval_run run; bool done = false;
    if (argc < 2) return 2;
    approval_open(&run, argv[1]);
    if (argc == 3 && !strcmp(argv[0], "guard")) done = approval_guard(&run, argv[2]);
    else if (argc == 5 && !strcmp(argv[0], "answer")) done = approval_answer(&run, argv[2], argv[3], argv[4]);
    else if (argc == 2 && !strcmp(argv[0], "take-up")) done = approval_take_up(&run);
    else if (argc == 2 && !strcmp(argv[0], "wake")) done = approval_wake(&run);
    else return 2;
    return done ? 0 : 1;
}
