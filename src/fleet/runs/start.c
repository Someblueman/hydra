#define _XOPEN_SOURCE 700
#include "fleet/runs/runs.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/workflow/run_status.h"
#include "fleet/workflow/workflow_bindings.h"
#include "fleet/workflow/workflow_data.h"
#include "fleet/workflow/workflow_task.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Nobody reads the record before it is whole, so its files are written plainly. */
bool run_put_file(const struct run_record *record, const char *name, const char *text) {
    char path[F_PATH]; int file; bool written;
    if (f_path(path, sizeof(path), record->directory, name) || (file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0) return false;
    written = !f_write_all(file, text, strlen(text));
    return !close(file) && written;
}
bool run_put(const struct run_record *record, const char *name, const char *value) {
    struct hydra_text text = {0}; char *line; bool written;
    hydra_text_format(&text, "%s\n", value); line = hydra_text_take(&text);
    written = line && !strpbrk(value, "\n\r") && run_put_file(record, name, line);
    free(line);
    return written;
}
static bool put_number(const struct run_record *record, const char *name, long value) {
    char text[32];
    return !f_format(text, sizeof(text), "%ld", value) && run_put(record, name, text);
}

/* A run that opens terminals needs a tmux that can. */
static bool tmux_ready(const struct f_caller *caller) {
    char *argv[] = {(char *)"tmux", (char *)"-V", NULL}, *version; const char *number; bool ready = false; struct f_capture cap = {0};
    if (f_run(argv, NULL, 0, 10, &cap) || cap.status || !cap.out || !*cap.out) {
        f_capture_free(&cap);
        return f_say_no(caller, "tmux_missing", "install tmux 3.0 or newer (apt/brew), then run hydra doctor", "tmux is not installed, not on PATH or does not work");
    }
    version = cap.out; version[strcspn(version, "\n")] = '\0';
    number = strpbrk(version, "0123456789");
    if (!number) (void)f_say_no(caller, "tmux_unknown", "install tmux 3.0 or newer, then run hydra doctor", "cannot determine the tmux version from '%s'", version);
    else if (strtol(number, NULL, 10) < 3) (void)f_say_no(caller, "tmux_old", "upgrade tmux to 3.0 or newer, then run hydra doctor", "%s is too old (need >= 3.0)", version);
    else ready = true;
    f_capture_free(&cap);
    return ready;
}
static bool wants_tmux(const struct definition *definition) {
    char *steps = definition_print(definition, "terminal"); bool wants = !steps || *steps;
    free(steps);
    return wants;
}

/* --- the parts of a record --- */

/* Where the project's checkout is, and the commit that the run starts from. */
static bool put_source(struct run_record *record) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", (char *)"HEAD", NULL}, *commit; struct f_capture cap = {0}; bool found = false;
    if (!f_run(argv, NULL, 0, 30, &cap) && !cap.status && cap.out && (commit = strchr(cap.out, '\n'))) {
        *commit++ = '\0'; commit[strcspn(commit, "\n")] = '\0';
        found = !f_copy(record->root, sizeof(record->root), cap.out) && !f_copy(record->commit, sizeof(record->commit), commit);
    }
    f_capture_free(&cap);
    if (found) return run_put(record, "base-commit", record->commit) || f_say_failed(record->caller);
    return f_say_no(record->caller, "no_commit", "commit once, then run the workflow again", "a run starts from a commit, and this checkout has none");
}
static bool name_run(struct run_record *record, const char *project, const char *file) {
    struct hydra_text seed = {0}; struct timespec now; char digest[65], *text;
    (void)clock_gettime(CLOCK_REALTIME, &now);
    hydra_text_format(&seed, "run|%s|workflow|%s|%lld.%ld|%ld\n", project, file, (long long)now.tv_sec, now.tv_nsec, (long)getpid());
    if (!(text = hydra_text_take(&seed))) return false;
    f_sha256_text(text, strlen(text), digest);
    free(text);
    return !f_format(record->id, sizeof(record->id), "run_%.20s", digest);
}
static bool put_header(struct run_record *record, const char *file, const struct definition *definition) {
    char project[64], created[32]; const char *user = getenv("USER"); time_t now = time(NULL); struct tm utc;
    return f_project_id(project) && name_run(record, project, file) && gmtime_r(&now, &utc) && strftime(created, sizeof(created), "%Y-%m-%dT%H:%M:%SZ", &utc) &&
        run_put(record, "run-id", record->id) && run_put(record, "schema-version", "1") && run_put(record, "recovery-count", "0") &&
        run_put(record, "project-id", project) && run_put(record, "definition-path", file) && run_put(record, "owner", user && *user ? user : "unknown") &&
        run_put(record, "created-at", created) && run_put(record, "workflow-id", definition->id) && put_number(record, "parallelism", definition->parallelism) &&
        put_number(record, "disk-mb", definition->disk_mb) && put_number(record, "max-heads", definition->max_heads);
}
static bool put_view(const struct run_record *record, const char *name, const struct definition *definition, const char *mode) {
    char *text = definition_print(definition, mode); bool written = text && run_put_file(record, name, text);
    free(text);
    return written;
}
static bool put_steps(const struct run_record *record, const struct definition *definition) {
    char name[320]; bool good = f_record_make(record->directory, "steps");
    for (size_t i = 0; good && i < definition->count; i++) {
        const char *id = definition->steps[i].id;
        good = !f_format(name, sizeof(name), "steps/%s", id) && f_record_make(record->directory, name) &&
            !f_format(name, sizeof(name), "steps/%s/state", id) && run_put(record, name, "queued") &&
            !f_format(name, sizeof(name), "steps/%s/attempts", id) && run_put(record, name, "0");
    }
    return good;
}
static bool put_data(const struct run_record *record, const char *file, const struct definition *definition) {
    char directory[F_PATH], *argv[] = {(char *)"init", (char *)record->directory, (char *)record->root, directory, definition->data, NULL}; json_object *answer; bool good;
    if (!*definition->data) return true;
    if (f_copy(directory, sizeof(directory), file) || !strrchr(directory, '/')) return false;
    *strrchr(directory, '/') = '\0';
    answer = wd_cli(5, argv); good = json_object_get_boolean(f_field(answer, "ok"));
    json_object_put(answer);
    return good || f_say_no(record->caller, "invalid_data", "inspect the data manifest, input types, paths, sizes, and digests", "workflow inputs could not be snapshotted and validated");
}
/* What later steps compare the record with, and the summary for a person. */
static bool put_digests(const struct run_record *record, const struct definition *definition) {
    char resolved[F_PATH], data[F_PATH], *paths[] = {resolved, data}, digests[2][WB_DIGEST], project[64], *summary; struct hydra_text text = {0};
    size_t count = *definition->data ? 2 : 1; bool written;
    if (f_path(resolved, sizeof(resolved), record->directory, "resolved.yml") || f_path(data, sizeof(data), record->directory, "data.json") || !wb_digests(paths, count, true, digests) ||
        !run_put(record, "definition-hash", digests[0]) || (count > 1 && !run_put(record, "data-hash", digests[1]))) return false;
    f_record_copy(record->directory, "project-id", project, sizeof(project));
    hydra_text_format(&text, "run_id\t%s\nproject_id\t%s\nworkflow_id\t%s\ndefinition_hash\t%s\nbase_commit\t%s\n", record->id, project, definition->id, digests[0], record->commit);
    hydra_text_format(&text, "parallelism\t%ld\ndisk_mb\t%ld\nmax_heads\t%ld\n", definition->parallelism, definition->disk_mb, definition->max_heads);
    summary = hydra_text_take(&text); written = summary && run_put_file(record, "manifest.tsv", summary);
    free(summary);
    return written;
}
static bool put_tasks(const struct run_record *record) {
    char *argv[] = {(char *)"init", (char *)record->directory, (char *)record->root, NULL}; json_object *answer, *error; bool good;
    if (!wb_has_tasks(record->directory)) return true;
    answer = wt_cli(3, argv); error = f_field(answer, "error"); good = json_object_get_boolean(f_field(answer, "ok"));
    if (!good) (void)f_say_no(record->caller, "invalid_binding", "check the hosts, projects and recipes that the task steps name", "%s", f_string(error, "message") ? f_string(error, "message") : "the remote tasks could not be prepared");
    json_object_put(answer);
    return good;
}
static bool put_definition(struct run_record *record, const char *file, const struct definition *definition) {
    return put_header(record, file, definition) && run_put_file(record, "events.jsonl", "") && put_view(record, "resolved.yml", definition, "normalized") &&
        put_view(record, "graph.tsv", definition, "runtime") && put_steps(record, definition);
}
static bool fill(struct run_record *record, const char *file, const struct definition *definition, const struct run_plan *plan) {
    return put_source(record) && (put_definition(record, file, definition) || f_say_failed(record->caller)) && put_data(record, file, definition) &&
        (put_digests(record, definition) || f_say_failed(record->caller)) && (!plan || run_put_plan(record, plan)) && put_tasks(record);
}

/* The whole record gets its name at once; *final is where it is then. */
static bool record_run(const struct f_caller *caller, const char *file, const struct definition *definition, const struct run_plan *plan, struct run_record *record, char final[F_PATH]) {
    char runs[F_PATH]; bool done;
    if (!run_status_runs(runs, caller->command, caller->json)) return false;
    if (f_mkdirs(runs) || f_format(record->directory, F_PATH, "%s/.run.XXXXXX", runs) || !mkdtemp(record->directory)) return f_say_failed(caller);
    if (!fill(record, file, definition, plan)) done = false;
    else done = (run_put(record, "state", "queued") && !f_path(final, F_PATH, runs, record->id) && !rename(record->directory, final)) || f_say_failed(caller);
    if (!done) (void)f_remove_tree(record->directory);
    return done;
}
int run_start(const struct f_caller *caller, const char *file, const struct run_plan *plan) {
    struct definition definition; struct run_record record = {.caller = caller}; char directory[F_PATH]; bool ready;
    ready = definition_ready(caller, file, &definition) && (!wants_tmux(&definition) || tmux_ready(caller)) && record_run(caller, file, &definition, plan, &record, directory);
    definition_free(&definition);
    if (plan) (void)f_remove_tree(plan->stage);
    if (!ready) return 1;
    (void)run_event(directory, "run.created", "");
    if (plan && plan->launch && !f_record_put(plan->launch, "run-id", record.id)) return f_say_failed(caller) ? 0 : 1;
    /* The driver starts processes, which must not print this once more. */
    if (puts(record.id) < 0 || fflush(stdout)) return 1;
    return run_drive(caller, directory);
}
