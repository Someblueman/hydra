#include "fleet/workflow/run_status.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/workflow/workflow_drive.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* A driver says every few seconds that it is there. */
#define HEARTBEAT_SECONDS 15

static bool number(const char *text) { return *text && strspn(text, "0123456789") == strlen(text); }
bool run_owner_active(const char *directory) {
    char started[F_PATH], *pid = f_record_text(directory, "owner-pid"); struct wdr_run none = {0}; bool active;
    active = pid && !f_path(started, sizeof(started), directory, "owner-start") && wdr_same_process(&none, pid, started);
    free(pid);
    return active;
}
bool run_owner_fresh(const char *directory) {
    char *heartbeat = f_record_text(directory, "heartbeat-at"); bool fresh;
    fresh = heartbeat && run_owner_active(directory) && number(heartbeat) && (long long)time(NULL) - strtoll(heartbeat, NULL, 10) <= HEARTBEAT_SECONDS;
    free(heartbeat);
    return fresh;
}
/* The driver of the latest drive, as its run.running event names it: native
 * (hydra-fleet workflow-drive) or shell. "" for a run that was never driven,
 * or only by a release that did not record it. */
static void driver_of(const char *directory, char driver[32]) {
    static const char mark[] = "\"type\":\"run.running\",\"detail\":\"driver=";
    char path[F_PATH], *line = NULL; size_t size = 0; FILE *events = f_path(path, sizeof(path), directory, "events.jsonl") ? NULL : fopen(path, "r");
    driver[0] = '\0';
    while (events && getline(&line, &size, events) > 0) {
        const char *name = strstr(line, mark); size_t length;
        if (!name) continue;
        length = strspn(name += sizeof(mark) - 1, "abcdefghijklmnopqrstuvwxyz");
        if (name[length] != '"' || length > 31) continue;
        memcpy(driver, name, length); driver[length] = '\0';
    }
    free(line);
    if (events) fclose(events);
}

/* missing names the file without which nothing true can be said of the run. */
struct status { const char *directory, *run, *missing; char *state, *graph, driver[32]; bool expired; };
static bool status_load(struct status *status, const char *directory, const char *run) {
    char path[F_PATH];
    *status = (struct status){.directory = directory, .run = run, .state = f_record_text(directory, "state")};
    if (!status->state) return false;
    if (!strcmp(status->state, "running") && !run_owner_fresh(directory)) { free(status->state); if (!(status->state = strdup("stale"))) return false; }
    if (!f_path(path, sizeof(path), directory, "retention.json")) status->expired = f_present(path) != F_MISSING;
    if (!f_path(path, sizeof(path), directory, "graph.tsv")) status->graph = f_read(path, F_LIMIT);
    driver_of(directory, status->driver);
    status->missing = !f_record_file(directory, "state") ? "state" : !status->graph ? "graph.tsv" : NULL;
    return true;
}
static void status_free(struct status *status) { free(status->state); free(status->graph); }

static char *next_column(char **rest) {
    char *column = *rest, *end = column + strcspn(column, "\t");
    *rest = *end ? end + 1 : end; *end = '\0';
    return column;
}
/* Why a step was not run, "" when it was. */
static char *skipped(const char *directory, const char *attempts) {
    char name[128];
    return f_format(name, sizeof(name), "attempt-%s/skipped", attempts) ? strdup("") : f_record_text(directory, name);
}
static void print_step_text(const char *directory, const char *id, const char *kind, const char *state, const char *attempts) {
    char *why = skipped(directory, attempts); bool ran = !why || !*why;
    printf("  %s [%s]: %s%s (attempts=%s)\n", id, kind, ran ? "" : "skipped, ", ran ? state : why, attempts);
    free(why);
}
static void print_step_json(const char *id, const char *state, const char *attempts, bool first) {
    fputs(first ? "{\"step_id\":" : ",{\"step_id\":", stdout); f_print_json(id); fputs(",\"state\":", stdout); f_print_json(state);
    printf(",\"attempts\":%s}", number(attempts) ? attempts : "null");
}
static void print_step(const struct status *status, const char *id, const char *kind, bool json, bool first) {
    char directory[F_PATH], *state, *attempts;
    if (f_format(directory, sizeof(directory), "%s/steps/%s", status->directory, id)) return;
    state = f_record_text(directory, "state"); attempts = f_record_text(directory, "attempts");
    if (state && attempts && json) print_step_json(id, state, attempts, first);
    else if (state && attempts) print_step_text(directory, id, kind, state, attempts);
    free(state); free(attempts);
}
static void print_steps(const struct status *status, bool json) {
    char *rest = NULL; bool first = true;
    for (char *line = status->graph ? strtok_r(status->graph, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) {
        const char *what = next_column(&line), *id = next_column(&line), *kind = next_column(&line);
        if (strcmp(what, "step")) continue;
        print_step(status, id, kind, json, first); first = false;
    }
}
static void print_json(const struct status *status) {
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"workflow status\",\"data\":{\"run_id\":\"%s\",\"state\":", status->run); f_print_json(status->state);
    printf(",\"source\":\"recorded\",\"driver\":\"%s\",\"evidence_expired\":%s,\"steps\":[", *status->driver ? status->driver : "unknown", status->expired ? "true" : "false");
    print_steps(status, true); puts("]}}");
}
static bool ended(const char *state) { return !strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled"); }
static void print_text(const struct status *status) {
    printf("Workflow %s: %s (source: recorded%s%s)\n", status->run, status->state, *status->driver ? ", driver: " : "", status->driver);
    if (status->expired) puts("  Evidence expired; this historical state is not a verified outcome.");
    print_steps(status, false);
    if (!strcmp(status->driver, "shell") && !ended(status->state))
        printf("  Started by the removed shell driver; hydra workflow resume %s continues it with hydra-fleet.\n", status->run);
}
bool run_status_print_text(const char *directory, const char *run) {
    struct status status; bool whole = status_load(&status, directory, run);
    if (whole) { print_text(&status); whole = !status.missing; }
    if (!whole) { fflush(stdout); fprintf(stderr, "Error: workflow run %s is damaged; this file cannot be read: %s/%s\n", run, directory, status.missing ? status.missing : "state"); }
    status_free(&status);
    return whole;
}
static int print_status_json(const char *directory, const char *run) {
    struct status status; bool whole = status_load(&status, directory, run) && !status.missing; int answer = 0;
    if (whole) print_json(&status);
    else answer = f_refuse(true, "workflow status", "run_damaged", "the state or the steps of the run cannot be read", "inspect the run directory");
    status_free(&status);
    return answer;
}

static int refuse_run(bool json, const char *code, const char *what, const char *run, const char *recovery) {
    struct hydra_text text = {0}; char *message;
    hydra_text_format(&text, "%s: %s", what, run); message = hydra_text_take(&text);
    (void)f_refuse(json, "workflow status", code, message ? message : what, recovery);
    free(message);
    return 1;
}
bool run_status_runs(char directory[F_PATH], const char *command, bool json) {
    char project[64];
    if (!f_project_id(project)) { (void)f_refuse(json, command, "not_initialized", "Hydra project identity is unavailable", "run hydra init"); return false; }
    return !f_format(directory, F_PATH, "%s/projects/%s/workflows/runs", f_state_root(), project);
}
int run_status_command(int argc, char **argv) {
    char runs[F_PATH], directory[F_PATH]; bool json = f_json_requested(argc, argv);
    if (argc < 1 || argc > 2) return f_refuse(json, "workflow status", "invalid_arguments", "status requires a run ID and optional --json", "run hydra workflow --help");
    if (!f_id(argv[0])) return refuse_run(json, "invalid_run_id", "invalid workflow run ID", argv[0], "use a run ID reported by hydra workflow run");
    if (!run_status_runs(runs, "workflow", json)) return 1;
    if (!f_record_directory(runs, argv[0]) || f_path(directory, sizeof(directory), runs, argv[0]))
        return refuse_run(json, "run_not_found", "workflow run not found", argv[0], "inspect the project workflow runs");
    if (argc == 2 && !strcmp(argv[1], "--json")) return print_status_json(directory, argv[0]);
    return run_status_print_text(directory, argv[0]) ? 0 : 1;
}
