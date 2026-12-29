#include "fleet/plan/plan_status.h"
#include "fleet/plan/plan_rounds.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/workflow/run_status.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define FINDING_LINES 60U
#define FINDING_BYTES (4U * 1024U * 1024U)

static int refuse(const char *code, const char *message, const char *recovery) { return f_refuse(false, "plan", code, message, recovery); }
/* When a run was created: in seconds of UTC, which sort as text, and by its
 * file, which tells two runs of one second apart. */
struct created { char *text; struct timespec written; };
static bool created_load(struct created *created, const char *directory) {
    char path[F_PATH]; struct stat file;
    if (f_path(path, sizeof(path), directory, "created-at") || stat(path, &file) || !(created->text = f_record_text(directory, "created-at"))) return false;
#ifdef __APPLE__
    created->written = file.st_mtimespec;
#else
    created->written = file.st_mtim;
#endif
    return true;
}
static bool created_before(const struct created *a, const struct created *b) {
    int order = strcmp(a->text, b->text);
    if (order) return order < 0;
    if (a->written.tv_sec != b->written.tv_sec) return a->written.tv_sec < b->written.tv_sec;
    return a->written.tv_nsec < b->written.tv_nsec;
}
static char *latest_run(const char *runs) {
    struct f_names names; char *latest = NULL, directory[F_PATH]; struct created newest = {0};
    bool loaded = f_names_load(&names, runs, "run_");
    for (size_t i = 0; loaded && i < names.count; i++) {
        struct created created;
        if (f_path(directory, sizeof(directory), runs, names.names[i]) || !f_record_file(directory, "compiled.json") || !created_load(&created, directory)) continue;
        if (latest && created_before(&created, &newest)) { free(created.text); continue; }
        free(latest); free(newest.text);
        latest = strdup(names.names[i]); newest = created;
    }
    free(newest.text); f_names_free(&names);
    return latest;
}
static int no_such_run(const char *run) {
    struct hydra_text text = {0}; char *message;
    hydra_text_format(&text, "no plan run %s", run); message = hydra_text_take(&text);
    (void)refuse("run_not_found", message ? message : "no such plan run", "run hydra plan status for the most recent plan run");
    free(message);
    return 1;
}
bool plan_run_find(char directory[F_PATH], const char *wanted) {
    char runs[F_PATH], *run; int status = 0;
    if (!run_status_runs(runs, "workflow", false)) return false;
    run = *wanted ? strdup(wanted) : latest_run(runs);
    if (!run) return !refuse("no_run", "no plan has run in this project yet", "approve a proposed plan with hydra plan approve");
    if (f_path(directory, F_PATH, runs, run) || !f_id(run) || !f_record_file(directory, "compiled.json")) status = no_such_run(run);
    free(run);
    return !status;
}

static char *field(const char *directory, const char *name) {
    char *value = f_record_text(directory, name);
    return value ? value : strdup("");
}
/* Prints before, the value and after. */
static void put(const char *before, const char *directory, const char *name, const char *after) {
    char *value = field(directory, name);
    printf("%s%s%s", before, value ? value : "", after); free(value);
}
static void put_indented(const char *text, size_t lines) {
    for (; *text && lines; lines--) {
        int length = (int)strcspn(text, "\n");
        printf("  %.*s\n", length, text);
        text += length; if (*text) text++;
    }
}
static size_t line_count(const char *text) {
    size_t lines = 0;
    for (; (text = strchr(text, '\n')); text++) lines++;
    return lines;
}
/* Adds the review's first lines, and where all of it is when that is cut. */
static void add_review(struct hydra_text *out, char *text, const char *path) {
    size_t lines = line_count(text), shown = 0; char *end = text;
    plan_clean(text, true); hydra_text_add(out, "The review:\n");
    for (; *end && shown < FINDING_LINES; shown++) { end += strcspn(end, "\n"); if (*end) end++; }
    *end = '\0'; hydra_text_add(out, text);
    if (end > text && end[-1] != '\n') hydra_text_add(out, "\n");
    if (lines > FINDING_LINES) hydra_text_format(out, "[...] (all of it: %s)\n", path);
}
char *plan_findings(const char *run, const char *gate) {
    char *review = plan_judged_review(run, gate), step[F_PATH], path[F_PATH], *attempt = NULL, *text = NULL; struct hydra_text out = {0};
    if (review && !f_format(step, sizeof(step), "%s/steps/%s", run, review)) attempt = field(step, "authoritative-attempt");
    if (attempt && !f_format(path, sizeof(path), "%s/attempt-%s/artifacts/review", step, attempt)) text = f_read(path, FINDING_BYTES);
    if (text) add_review(&out, text, path);
    free(review); free(attempt); free(text);
    return hydra_text_take(&out);
}
static void print_findings(const char *run, const char *gate) {
    char *text = plan_findings(run, gate), *rest = text ? strchr(text, '\n') : NULL;
    if (rest) { *rest++ = '\0'; puts(text); put_indented(rest, SIZE_MAX); }
    free(text);
}
/* An open question with the commit it is about and how to answer it. */
static void print_question(const char *run, const char *id, const char *step, const char *request) {
    char *commit = field(request, "commit"), *base = field(run, "base-commit");
    printf("\nStep %s asks you:\n", step); put("  ", request, "message", "\n");
    printf("It is about commit %.12s on ", commit ? commit : ""); put("", request, "head", "");
    printf("; the plan started from %.12s.\n", base ? base : "");
    print_findings(run, step);
    printf("Answer with: hydra plan decide approve|reject %s --step %s\n", id, step);
    free(commit); free(base);
}
bool plan_step_asks(const char *run, const char *step, char request[F_PATH]) {
    char directory[F_PATH], *state = NULL, *number = NULL; bool asks = false;
    if (f_format(directory, sizeof(directory), "%s/steps/%s", run, step)) return false;
    state = field(directory, "state"); number = field(directory, "request-id");
    if (state && number && !strcmp(state, "waiting-approval") && !f_format(request, F_PATH, "%s/approvals/%s", run, number))
        asks = !f_record_directory(request, "decision");
    free(state); free(number);
    return asks;
}
static void print_questions(const char *run, const char *id) {
    char steps[F_PATH], request[F_PATH]; struct f_names names;
    if (f_path(steps, sizeof(steps), run, "steps")) return;
    if (f_names_load(&names, steps, ""))
        for (size_t i = 0; i < names.count; i++) if (plan_step_asks(run, names.names[i], request)) print_question(run, id, names.names[i], request);
    f_names_free(&names);
}
bool plan_asks_away(const char *run) { return f_record_file(run, "away/question") && !f_record_file(run, "away/decision"); }
/* What a plan on another computer asks, as the away worker recorded it. */
static void print_away_question(const char *run, const char *id) {
    char *review, path[F_PATH];
    if (!plan_asks_away(run)) return;
    put("\nStep ", run, "away/question-step", ""); put(" asks you, on ", run, "away/host", ":\n"); put("  ", run, "away/question", "\n");
    put("It is about ", run, "away/about", " there.\n");
    if (!f_path(path, sizeof(path), run, "away/review") && (review = f_read(path, FINDING_BYTES))) { put_indented(review, SIZE_MAX); free(review); }
    printf("Answer with: hydra plan decide approve|reject %s\n", id);
}
static bool out_of_time(const char *run) {
    char path[F_PATH], *line = NULL; size_t size = 0; FILE *events = f_path(path, sizeof(path), run, "events.jsonl") ? NULL : fopen(path, "r"); bool found = false;
    while (events && !found && getline(&line, &size, events) > 0) found = strstr(line, "\"type\":\"run.budget_exhausted\"") != NULL;
    free(line);
    if (events) fclose(events);
    return found;
}
static void print_place(const char *run) {
    char path[F_PATH], *away;
    if (f_record_file(run, "away/host")) {
        put("\nThe plan runs on ", run, "away/host", "");
        away = f_path(path, sizeof(path), run, "away/run") ? NULL : f_read(path, F_LIMIT);
        if (away && *away) put(" as ", run, "away/run", "");
        puts("."); free(away);
    }
    if (f_record_file(run, "placed")) put("\nThe plan runs on this computer: ", run, "placed", ".\n");
}
static void print_next(const char *run, const char *id, const char *state) {
    static const char *const unsuccessful[] = {"failed", "cancelled", "recovery-required", NULL};
    if (!strcmp(state, "succeeded")) { printf("\nResult ready: hydra plan review %s\n", id); return; }
    if (f_listed(unsuccessful, state)) {
        if (out_of_time(run)) puts("\nThe plan reached its time limit, so Hydra stopped it. Give its steps a longer timeout and run it again.");
        printf("\nThe run did not succeed. hydra plan review %s shows each step and its log.\n", id);
        return;
    }
    print_questions(run, id);
    if (!strcmp(state, "waiting-approval")) return;
    print_away_question(run, id);
    printf("\nStill running. Run hydra plan status %s again to follow it.\n", id);
}
int plan_status_command(int argc, char **argv) {
    char directory[F_PATH], *state; const char *id;
    if (argc > 1) return refuse("invalid_arguments", "status takes at most one run ID", "run hydra plan --help");
    if (!plan_run_find(directory, argc ? argv[0] : "")) return 1;
    id = strrchr(directory, '/') + 1;
    (void)run_status_print_text(directory, id);
    print_place(directory);
    state = field(directory, "state");
    print_next(directory, id, state ? state : "");
    free(state);
    return 0;
}
