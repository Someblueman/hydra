#define _XOPEN_SOURCE 700
#include "fleet/approval/approval.h"
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/workflow/workflow_bindings.h"
#include "fleet/workflow/workflow_data.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* --- the step in the run's files --- */

static bool split(struct step_row *row) {
    char *at = row->text;
    for (size_t i = 0; i < ROW_FIELDS; i++) {
        char *tab = strchr(at, '\t');
        /* The last one takes what is left. */
        if (tab && i + 1 < ROW_FIELDS) *tab = '\0';
        row->field[i] = strcmp(at, "-") ? at : at + 1;
        at = tab && i + 1 < ROW_FIELDS ? tab + 1 : at + strlen(at);
    }
    return true;
}
static bool starts(const char *line, const char *word) {
    size_t length = strlen(word);
    return !strncmp(line, word, length) && (line[length] == '\t' || !line[length]);
}
static bool named(const char *line, const char *tag, const char *id) {
    if (tag && !starts(line, tag)) return false;
    return !id || starts(tag ? line + strcspn(line, "\t") + (line[strcspn(line, "\t")] != '\0') : line, id);
}
bool step_row(struct step_row *row, const char *run, const char *file, const char *tag, const char *id) {
    char path[F_PATH], *text = f_path(path, sizeof(path), run, file) ? NULL : f_read(path, F_LIMIT), *rest = NULL;
    *row = (struct step_row){0};
    for (char *line = text ? strtok_r(text, "\n", &rest) : NULL; line && !row->text; line = strtok_r(NULL, "\n", &rest))
        if (named(line, tag, id) && !(row->text = strdup(line))) break;
    free(text);
    return row->text && split(row);
}
void step_row_free(struct step_row *row) { free(row->text); *row = (struct step_row){0}; }
bool step_does(const struct step *step, const char *what) { return !strcmp(step->does, what); }
bool step_file(const struct step *step, const char *name, char path[F_PATH]) { return !f_path(path, F_PATH, step->attempt, name); }
bool step_answer(const struct step *step, const char *name, json_object *answer) {
    char path[F_PATH]; struct hydra_text text = {0}; char *line; bool ok = json_object_get_boolean(f_field(answer, "ok"));
    if (answer) hydra_text_format(&text, "%s\n", json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    line = hydra_text_take(&text);
    ok = line && step_file(step, name, path) && !f_write(path, line, strlen(line), true) && ok;
    free(line); json_object_put(answer);
    return ok;
}
void step_event(struct step *step, const char *type, const char *detail) { (void)wdr_event(&step->run, step->id, type, detail); }
bool step_data(struct step *step, const char *what, const char *answer) {
    char *argv[] = {(char *)what, (char *)step->run.dir, (char *)step->id, step->attempt, NULL};
    return step_answer(step, answer, wd_cli(4, argv));
}

/* --- before --- */

/* Records why the attempt did not start. The driver may end the run as soon as
 * it reads the state, so the event comes first. */
static int refuse(struct step *step, const char *state, const char *detail) {
    bool failed = !strcmp(state, "failed"), recorded = !failed || f_record_put(step->attempt, "exit-code", "1");
    step_event(step, failed ? "step.failed" : "step.recovery_required", detail);
    return f_record_put(step->record, "state", state) && recorded ? 1 : 2;
}
static bool take_inputs(struct step *step) {
    return wb_same_definition_of_data(step->run.dir) && step_data(step, "prepare", "data-preparation.json") &&
        step_file(step, "inputs", step->inputs) && step_file(step, "outputs", step->outputs) &&
        !setenv("HYDRA_WORKFLOW_INPUTS_DIR", step->inputs, 1) && !setenv("HYDRA_WORKFLOW_OUTPUTS_DIR", step->outputs, 1);
}
static bool take_context(struct step *step) {
    char compiled[F_PATH], context[F_PATH], *argv[] = {(char *)"check-context", compiled, (char *)step->id, NULL};
    return !f_path(compiled, sizeof(compiled), step->run.dir, "compiled.json") && step_answer(step, "validation-context.json", plan_cli(3, argv)) &&
        step_file(step, "validation-context.json", context) && !setenv("HYDRA_WORKFLOW_VALIDATION_FILE", context, 1);
}
static bool answers_hold(const struct step *step) {
    struct approval_run questions;
    approval_open(&questions, step->run.dir);
    return approval_guard(&questions, step->id);
}
static bool take_hook(struct step *step) {
    if (!step_row(&step->hook, step->run.dir, "plan-hooks.tsv", NULL, step->id)) return true;
    step->does = step->hook.field[1]; step->head = step->hook.field[2]; step->rest = step->hook.field[3];
    return !*step->does || step_prepare(step);
}
/* NULL, or why the attempt cannot start: the run's state and the detail. */
struct obstacle { const char *state, *detail; };
static struct obstacle obstacle(struct step *step) {
    struct obstacle none = {NULL, NULL}, stale = {"recovery-required", NULL}, failed = {"failed", NULL};
    if (step->plan && plan_run_guard(step->run.dir, false)) { stale.detail = "stale_plan"; return stale; }
    if (!answers_hold(step)) { stale.detail = "stale_approval"; return stale; }
    if (step->data && !take_inputs(step)) { failed.detail = "invalid_inputs"; return failed; }
    if (!step->plan) (void)unsetenv("HYDRA_WORKFLOW_VALIDATION_FILE");
    else if (!take_context(step)) { failed.detail = "invalid_validation_context"; return failed; }
    if (take_hook(step)) return none;
    failed.detail = "worker_head_unavailable";
    return failed;
}

/* --- the work --- */

/* A check of uncommitted changes would vouch for a commit without them. */
static void explain_changes(const struct step *step, FILE *say) {
    char path[F_PATH], *changes = step_file(step, "head-changes", path) ? f_read(path, F_LIMIT) : NULL, *rest = NULL; size_t count = 0;
    fputs("Hydra did not run this check: an earlier command changed tracked files that are not in the commit it checks:\n", say);
    for (char *line = changes ? strtok_r(changes, "\n", &rest) : NULL; line && count++ < 20; line = strtok_r(NULL, "\n", &rest)) fprintf(say, "  %s\n", line);
    fputs("Let an agent step make those changes, so that Hydra commits them, or restore the files before the check.\n", say);
    free(changes);
}
static step_job job_of(const struct step *step) {
    static const struct { const char *does; step_job job; } jobs[] = {{"merge", step_merge}, {"away", step_away}, {"push", step_push}, {"checks", step_checks}};
    if (step->round.turn == PLAN_ROUND_SKIP) return step_skip;
    for (size_t i = 0; i < sizeof(jobs) / sizeof(*jobs); i++) if (step_does(step, jobs[i].does)) return jobs[i].job;
    return step_command;
}
static int work(struct step *step, FILE *say) {
    char out[F_PATH], errors[F_PATH];
    if (step_does(step, "command") && f_record_file(step->attempt, "head-changes")) {
        explain_changes(step, say);
        step_event(step, "step.check_unbound", "uncommitted_changes");
        return 1;
    }
    if (step->round.turn == PLAN_ROUND_SKIP) step_event(step, "step.skipped", "");
    if (!step_file(step, "stdout", out) || !step_file(step, "stderr", errors)) return 1;
    return step_run(step, job_of(step), out, errors);
}

/* --- after --- */

static bool agent_done(struct step *step, FILE *say) {
    if (step->round.turn == PLAN_ROUND_SKIP) return step_offer_commit(step);
    if (!step_commit(step, say)) { step_event(step, "step.commit_failed", ""); return false; }
    if (strcmp(step->rest, "changes") || !step_unchanged(step)) return true;
    step_explain_unchanged(step, say);
    step_event(step, "step.no_changes", "");
    return false;
}
/* Hydra writes a command check's report from the exit status and the commit
 * the command ran on. */
static bool command_done(struct step *step) {
    if (!git_record_head(step->tree, step->attempt, "head-commit-after")) return false;
    if (!step_does(step, "command") || !plan_command_report(step->run.dir, step->id, step->attempt)) return true;
    step_event(step, "step.check_unbound", "");
    return false;
}
/* What a step on one of a plan's heads leaves for the steps after it. */
static bool hook_done(struct step *step, FILE *say) {
    if (step_does(step, "") || step_does(step, "review") || step_does(step, "push") || step_does(step, "checks")) return true;
    if (step_does(step, "agent")) return agent_done(step, say);
    if (step_does(step, "merge") || step_does(step, "away")) return step_offer_commit(step);
    return command_done(step);
}
/* What a command wrote with the user's umask becomes evidence of the run:
 * others lose their right to change it. */
static void close_tree(const char *directory, int depth) {
    DIR *entries = opendir(directory); struct dirent *entry;
    while (entries && (entry = readdir(entries))) {
        char path[F_PATH]; struct stat info;
        if (!strcmp(entry->d_name, "..") || f_path(path, sizeof(path), directory, entry->d_name) || lstat(path, &info)) continue;
        if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) continue;
        if (info.st_uid == geteuid() && (info.st_mode & (S_IWGRP | S_IWOTH))) (void)chmod(path, info.st_mode & 07777 & ~(mode_t)(S_IWGRP | S_IWOTH));
        if (S_ISDIR(info.st_mode) && strcmp(entry->d_name, ".") && depth < 64) close_tree(path, depth + 1);
    }
    if (entries) (void)closedir(entries);
}
static bool seal(struct step *step) {
    if (step_data(step, "seal", "data-seal.json")) return true;
    step_event(step, "step.invalid_outputs", "");
    return false;
}
static int settle(struct step *step, int code) {
    char text[32], detail[64];
    bool saved = f_record_put_number(step->attempt, "exit-code", code) && f_record_put_number(step->attempt, "completed-at", (int64_t)time(NULL));
    if (!wdr_run_has(&step->run, "cancel-requested")) return !f_format(text, sizeof(text), "%d", code) && !wdr_attempt_result(&step->run, step->index, text) && saved ? 0 : 1;
    if (f_format(detail, sizeof(detail), "attempt=%s", strrchr(step->attempt, '-') + 1)) return 1;
    step_event(step, "step.cancelled", detail);
    return f_record_put(step->record, "state", "cancelled") && saved ? 0 : 1;
}
static int attempt(struct step *step) {
    struct obstacle in_the_way; char path[F_PATH]; FILE *say; int code;
    step_trap();
    in_the_way = obstacle(step);
    if (in_the_way.state) return refuse(step, in_the_way.state, in_the_way.detail);
    if (!step_file(step, "stdout", path) || wdr_private_touch(path) || !step_file(step, "stderr", path) || wdr_private_touch(path) || !(say = fopen(path, "a"))) return 1;
    (void)setvbuf(say, NULL, _IOLBF, BUFSIZ);
    code = work(step, say);
    /* A reviewer that fails gave no verdict: the gate behind it asks the user. */
    if (step_does(step, "review") && step->round.turn != PLAN_ROUND_SKIP && !step_cancelled()) code = step_review_finish(step, code) ? 0 : 1;
    if (!code && !hook_done(step, say)) code = 1;
    (void)fclose(say);
    if (step->data) close_tree(step->outputs, 0);
    if (!code && step->data && !seal(step)) code = 1;
    return settle(step, code);
}

/* --- the process --- */

static bool open_step(struct step *step, const char *run, const char *id, const char *number) {
    long index; const char *locale = getenv("LC_ALL");
    *step = (struct step){.id = id, .does = "", .head = "", .rest = ""};
    if ((locale && !(step->locale = strdup(locale))) || setenv("LC_ALL", "C", 1) || wdr_load(&step->run, run) || (index = wdr_find(&step->run, id)) < 0) return false;
    step->index = (size_t)index;
    step->plan = wdr_run_has(&step->run, "compiled.json"); step->data = wdr_run_has(&step->run, "data.json");
    return !f_format(step->record, sizeof(step->record), "%s/steps/%s", run, id) && !f_format(step->attempt, sizeof(step->attempt), "%s/attempt-%s", step->record, number) &&
        step_row(&step->row, run, "graph.tsv", "step", id);
}
int step_work(const char *run, const char *id, const char *number) {
    struct step step; int status = 1;
    if (open_step(&step, run, id, number)) status = strcmp(step.row.field[ROW_KIND], "task") ? attempt(&step) : step_task(&step);
    step_row_free(&step.row); step_row_free(&step.hook); wdr_free(&step.run); free(step.locale);
    return status;
}
