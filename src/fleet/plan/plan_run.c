#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/support/sha256.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_push.h"
#include "fleet/task/task.h"
#include "fleet/workflow/workflow_data.h"
#include "hydra_text.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Facts the run driver needs about a compiled plan's steps, and the commit a
 * worker head reached. Only already admitted artifacts are read here. */

static const char *step_head(json_object *step) { return f_string(f_field(step, "args"), "head"); }
static bool kind_is(json_object *step, const char *kind) {
    const char *value = f_string(step, "kind");
    return value && !strcmp(value, kind);
}
static bool agent_step(json_object *step) { return kind_is(step, "exec") && f_string(f_field(step, "args"), "profile") && !plan_review_step(step); }
static bool merge_step(json_object *step) { return kind_is(step, "exec") && f_field(f_field(step, "args"), "merge"); }
/* A step whose work another computer does. */
bool plan_away_step(json_object *step) { return kind_is(step, "exec") && f_field(f_field(step, "args"), "away"); }
/* A step whose work Hydra leaves on its head as a commit. */
bool plan_commits(json_object *step) { return agent_step(step) || merge_step(step) || plan_away_step(step); }
/* A step that stops the run until the user answers its question. */
bool plan_human(json_object *step) { return kind_is(step, PLAN_HUMAN_KIND); }
static bool argv_step(json_object *step) { return kind_is(step, "exec") && f_field(f_field(step, "args"), "argv"); }

/* A head is the plan's own when one of its spawn steps creates it. */
bool plan_spawns(json_object *steps, const char *head) {
    if (!head) return false;
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        const char *branch = f_string(f_field(step, "args"), "branch");
        if (kind_is(step, "spawn") && branch && !strcmp(branch, head)) return true;
    }
    return false;
}

const char *plan_command_check(json_object *plan, const char *step) {
    json_object *checks = f_field(plan, "checks");
    for (size_t i = 0; step && i < json_object_array_length(checks); i++) {
        json_object *check = json_object_array_get_idx(checks, i);
        const char *owner = f_string(check, "step"), *method = f_string(check, "method");
        if (owner && method && !strcmp(owner, step) && !strcmp(method, "command")) return f_string(check, "id");
    }
    return NULL;
}

/* The head whose commits every deliverable is, or NULL when there is no one
 * such head. */
const char *plan_result_head(json_object *plan) {
    json_object *deliverables = f_field(plan, "deliverables"), *steps = f_field(plan, "steps");
    const char *result = NULL;
    for (size_t i = 0; i < json_object_array_length(deliverables); i++) {
        json_object *item = json_object_array_get_idx(deliverables, i), *step = plan_find(steps, f_string(item, "step"));
        const char *head = step_head(step), *output = f_string(item, "output");
        if (!plan_commits(step) || !output || strcmp(output, "commit") || !plan_spawns(steps, head)) return NULL;
        if (result && strcmp(result, head)) return NULL;
        result = head;
    }
    return result;
}

/* The hook of a step that Hydra does outside the worktree, or NULL. */
static const char *send_step(json_object *step) {
    return plan_push_step(step) ? "push" : plan_checks_step(step) ? "checks" : plan_away_step(step) ? "away" : NULL;
}
static void command_hook(const char *id, const char *head, const char *check, FILE *out) {
    if (check) fprintf(out, "%s\tcommand\t%s\t%s\n", id, head, check);
    else fprintf(out, "%s\trun\t%s\n", id, head);
}
static void merge_hook(json_object *step, const char *id, const char *head, FILE *out) {
    json_object *merge = f_field(f_field(step, "args"), "merge");
    fprintf(out, "%s\tmerge\t%s\t", id, head);
    for (size_t i = 0; i < json_object_array_length(merge); i++) fprintf(out, "%s%s", i ? "," : "", f_text(json_object_array_get_idx(merge, i)));
    fputc('\n', out);
}

/* An agent step that declares writes and is not there to judge or to answer a
 * review (whose findings can be wrong) has done nothing if no file changed. */
static bool has_to_change(json_object *step) {
    const char *role = f_string(step, "role");
    return json_object_array_length(f_field(step, "writes")) > 0 && !f_field(f_field(step, "args"), "fixes") && role && strcmp(role, "verify");
}

static void agent_hook(json_object *step, const char *id, const char *head, FILE *out) {
    fprintf(out, "%s\tagent\t%s%s\n", id, head, has_to_change(step) ? "\tchanges" : "");
}
static void send_hook(json_object *step, const char *id, const char *head, FILE *out) {
    fprintf(out, "%s\t%s\t%s\n", id, send_step(step), head);
}

/* One line per exec step on a head the plan spawns: "step<TAB>agent<TAB>head"
 * for agent steps, whose changes Hydra commits afterwards, with a last field
 * "changes" when the step fails without any;
 * "step<TAB>merge<TAB>head<TAB>step,step" for a merge step, which Hydra runs;
 * "step<TAB>review<TAB>head<TAB>step" for a review of that step's commit;
 * "step<TAB>away<TAB>head" for a step whose work another computer does;
 * "step<TAB>push<TAB>head" and "step<TAB>checks<TAB>head" for these;
 * "step<TAB>command<TAB>head<TAB>check" for a step whose report Hydra writes;
 * "step<TAB>run<TAB>head" for any other command. */
int plan_hooks(json_object *compiled, FILE *out) {
    json_object *plan = f_field(compiled, "plan"), *steps = f_field(plan, "steps");
    if (!plan_list(steps, 1, PLAN_STEPS)) return -1;
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        const char *id = f_string(step, "id"), *head = step_head(step);
        if (!plan_id(id) || !plan_id(head) || !plan_spawns(steps, head)) continue;
        if (agent_step(step)) agent_hook(step, id, head, out);
        else if (plan_review_step(step)) fprintf(out, "%s\treview\t%s\t%s\n", id, head, f_string(f_field(step, "args"), "review"));
        else if (send_step(step)) send_hook(step, id, head, out);
        else if (merge_step(step)) merge_hook(step, id, head, out);
        else if (argv_step(step)) command_hook(id, head, plan_command_check(plan, id), out);
    }
    return ferror(out) ? -1 : 0;
}

/* The full commit ID that directory/name holds. */
static bool commit_line(const char *directory, const char *name, char commit[65]) {
    char *text = f_read_line(directory, name, 128);
    bool found = text && (task_hex(text, 40) || task_hex(text, 64)) && !f_copy(commit, 65, text);
    free(text);
    return found;
}
/* A commit a succeeded step recorded in its authoritative attempt. */
static bool recorded_commit(const char *run, const char *step, const char *name, char commit[65]) {
    char directory[F_PATH];
    return !wd_producer_directory(run, step, directory) && commit_line(directory, name, commit);
}

static bool check_owner(json_object *plan, const char *step) {
    json_object *checks = f_field(plan, "checks");
    for (size_t i = 0; step && i < json_object_array_length(checks); i++) {
        const char *owner = f_string(json_object_array_get_idx(checks, i), "step");
        if (owner && !strcmp(owner, step)) return true;
    }
    return false;
}
/* Whether tracked files differed from the commit when the step started. */
static bool started_changed(const char *run, const char *step) {
    char directory[F_PATH], path[F_PATH];
    return !wd_producer_directory(run, step, directory) && !f_path(path, sizeof(path), directory, "head-changes") && !access(path, F_OK);
}
/* Every command that ran after the agent step on the same head must have
 * started and ended on that agent step's commit, and a check among them on
 * the commit's own files. */
static bool commands_on(const char *run, json_object *plan, int agent, const char *branch, const char *commit) {
    json_object *steps = f_field(plan, "steps");
    bool reach[PLAN_STEPS][PLAN_STEPS];
    plan_reachability(steps, reach, NULL);
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        const char *head = step_head(step), *id = f_string(step, "id");
        char before[65], after[65];
        if (!argv_step(step) || !head || strcmp(head, branch) || !reach[i][agent]) continue;
        if (!recorded_commit(run, id, "head-commit", before)) continue;
        if (strcmp(before, commit) || !recorded_commit(run, id, "head-commit-after", after) || strcmp(after, commit)) return false;
        if (check_owner(plan, id) && started_changed(run, id)) return false;
    }
    return true;
}
/* The step whose output a check examines, or -1. */
static int check_subject(json_object *plan, json_object *check) {
    json_object *steps = f_field(plan, "steps"), *data = f_field(f_field(plan, "data"), "steps");
    const char *step = f_string(check, "step"), *input = f_string(check, "input");
    return step && input ? plan_index(steps, f_string(f_field(f_field(f_field(data, step), "inputs"), input), "step")) : -1;
}
/* Whether a check covers the agent step's work: it runs after it, and on
 * another head it must also examine what that step or a later one left on this
 * branch. A check of a branch that merged this one covers only the merge. */
static bool checked_after(json_object *plan, int agent, const char *branch) {
    json_object *steps = f_field(plan, "steps"), *checks = f_field(plan, "checks");
    bool reach[PLAN_STEPS][PLAN_STEPS];
    plan_reachability(steps, reach, NULL);
    for (size_t i = 0; i < json_object_array_length(checks); i++) {
        json_object *check = json_object_array_get_idx(checks, i);
        int step = plan_index(steps, f_string(check, "step")), subject = check_subject(plan, check);
        const char *head;
        if (step < 0 || !reach[step][agent]) continue;
        head = step_head(json_object_array_get_idx(steps, (size_t)step));
        if (subject == agent || (head && !strcmp(head, branch))) return true;
        if (subject < 0 || !reach[subject][agent]) continue;
        head = step_head(json_object_array_get_idx(steps, (size_t)subject));
        if (head && !strcmp(head, branch)) return true;
    }
    return false;
}
/* An agent that assesses the work and leaves the commit as it was has not
 * become the author of that commit. */
static bool assessed_only(json_object *step, const char *before, const char *after) {
    const char *role = f_string(step, "role");
    return role && !strcmp(role, "verify") && !strcmp(before, after);
}

int plan_head_commit(const char *run, json_object *plan, const char *branch, char commit[65]) {
    json_object *steps = f_field(plan, "steps");
    size_t order[PLAN_STEPS], count;
    int agent = -1;
    commit[0] = '\0';
    if (!branch || !plan_list(steps, 1, PLAN_STEPS)) return -1;
    /* The last agent step to run, which need not be the last one listed. */
    count = plan_order(steps, order);
    for (size_t i = 0; i < count; i++) {
        json_object *step = json_object_array_get_idx(steps, order[i]);
        const char *head = step_head(step);
        char value[65];
        if (!plan_commits(step) || !head || strcmp(head, branch)) continue;
        if (recorded_commit(run, f_string(step, "id"), "commit", value) && !assessed_only(step, commit, value)) { (void)f_copy(commit, 65, value); agent = (int)order[i]; }
    }
    if (agent < 0) return -1;
    if (!commands_on(run, plan, agent, branch, commit)) return -2;
    return checked_after(plan, agent, branch) ? 0 : -3;
}

static json_object *owned_requirements(json_object *plan, const char *check) {
    json_object *requirements = f_field(plan, "requirements"), *ids = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(requirements); i++) {
        json_object *requirement = json_object_array_get_idx(requirements, i);
        const char *owner = f_string(requirement, "check");
        if (owner && !strcmp(owner, check)) json_object_array_add(ids, json_object_new_string(f_string(requirement, "id")));
    }
    return ids;
}
void plan_argv_text(json_object *argv, char *out, size_t size) {
    struct hydra_text text = {0};
    char *whole;
    for (size_t i = 0; i < json_object_array_length(argv); i++) {
        const char *word = f_text(json_object_array_get_idx(argv, i));
        hydra_text_format(&text, "%s%s", i ? " " : "", word ? word : "?");
    }
    whole = hydra_text_take(&text);
    (void)hydra_text_show(out, size, whole ? whole : "?");
    free(whole);
}
static bool recorded_equals(const char *attempt, const char *name, const char *commit) {
    char recorded[65];
    return commit_line(attempt, name, recorded) && !strcmp(recorded, commit);
}
/* The commit the subject names, when the step started and ended on it. */
static bool subject_commit(const char *attempt, const char *input, char commit[65]) {
    char inputs[F_PATH];
    return !f_path(inputs, sizeof(inputs), attempt, "inputs") && commit_line(inputs, input, commit) &&
        recorded_equals(attempt, "head-commit", commit) && recorded_equals(attempt, "head-commit-after", commit);
}
/* Untracked files are not in the commit, and a build may leave them, so they
 * do not fail a check: its evidence says that they were there. */
static void untracked_note(const char *attempt, struct hydra_text *out) {
    char *count = f_read_line(attempt, "head-untracked", 32), *ignored = f_read_line(attempt, "head-ignored", 512);
    if (count) hydra_text_format(out, "; untracked files not in that commit were present: %s", count);
    if (ignored) hydra_text_format(out, "; ignored files the agent made, not in that commit, were present: %s", ignored);
    free(count); free(ignored);
}
/* NULL when the evidence cannot be written down whole. */
static json_object *command_evidence(json_object *plan, json_object *check, json_object *step, const char *commit, const char *subject, const char *attempt) {
    json_object *report;
    struct hydra_text text = {0};
    char command[1024], *evidence;
    plan_argv_text(f_field(f_field(step, "args"), "argv"), command, sizeof(command));
    hydra_text_format(&text, "%s exited 0 on commit %s", command, commit);
    untracked_note(attempt, &text);
    if (!(evidence = hydra_text_take(&text))) return NULL;
    report = json_object_new_object();
    json_object_object_add(report, "schema_version", json_object_new_int(1));
    f_string_add(report, "verdict", "pass");
    f_string_add(report, "subject_sha256", subject);
    json_object_object_add(report, "requirements", owned_requirements(plan, f_string(check, "id")));
    f_string_add(report, "evidence", evidence);
    free(evidence);
    return report;
}
static int write_report(json_object *report, const char *path) {
    const char *text = json_object_to_json_string_ext(report, JSON_C_TO_STRING_PLAIN);
    return f_write(path, text, strlen(text), true);
}

/* Called only after the step's command exited 0. The report path is removed
 * first, so whatever the command wrote there never stands as the report. */
int plan_command_report(const char *run, const char *step, const char *attempt) {
    json_object *compiled = plan_run_definition(run), *plan = f_field(compiled, "plan"), *check, *declaration, *report = NULL;
    char path[F_PATH], input[F_PATH], commit[65], subject[65];
    const char *id = plan_command_check(plan, step), *file, *name;
    int status = -1, index = plan_index(f_field(plan, "steps"), step);
    check = id ? plan_find(f_field(plan, "checks"), id) : NULL;
    name = f_string(check, "input");
    declaration = f_field(f_field(f_field(f_field(f_field(compiled, "data"), "steps"), step), "outputs"), f_string(check, "report"));
    file = f_string(declaration, "path");
    if (!check || index < 0 || !file || !task_path(file) || snprintf(path, sizeof(path), "%s/outputs/%s", attempt, file) >= (int)sizeof(path)) goto done;
    if (unlink(path) && errno != ENOENT) goto done;
    if (!plan_id(name) || !subject_commit(attempt, name, commit) ||
        snprintf(input, sizeof(input), "%s/inputs/%s", attempt, name) >= (int)sizeof(input) || f_hash(input, subject)) goto done;
    report = command_evidence(plan, check, json_object_array_get_idx(f_field(plan, "steps"), (size_t)index), commit, subject, attempt);
    if (report) status = write_report(report, path);
done:
    json_object_put(report); json_object_put(compiled);
    return status;
}

/* The check before every step and at the finish guards the plan as it was
 * approved and the inputs the run copied at its start, not the live checkout:
 * the compiled artifact must still have the accepted digest, the run's data
 * manifest, definition and graph must be the ones recorded at admission, and
 * each copied input must still have the digest its receipt and the plan bind.
 * Everything is read and hashed in this process. A source checkout that moved
 * since is recorded once as a warning in plan-warnings and never fails it. */
#define GUARD_RECORD "plan-guard.json"
static const char *const guarded_files[] = {"resolved.yml", "graph.tsv", "data.json", "parallelism", "disk-mb", "max-heads"};

static bool run_file_digest(const char *run, const char *name, char digest[65]) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), run, name) && !f_sha256_file(path, digest);
}
static json_object *guard_digests(const char *run) {
    json_object *record = json_object_new_object();
    char digest[65];
    json_object_object_add(record, "schema_version", json_object_new_int(1));
    for (size_t i = 0; i < sizeof(guarded_files) / sizeof(guarded_files[0]); i++) {
        if (!run_file_digest(run, guarded_files[i], digest)) { json_object_put(record); return NULL; }
        f_string_add(record, guarded_files[i], digest);
    }
    return record;
}
static bool accepted_artifact(const char *run, json_object *compiled) {
    char digest[65];
    return compiled && !plan_digest(compiled, digest) && plan_accepted(run, digest);
}
/* Each input the run copied at its start, against its receipt and the plan. */
static bool copied_inputs(const char *run, json_object *compiled) {
    json_object *inputs = f_field(f_field(compiled, "data"), "inputs"), *receipt = task_read_record(run, "inputs.json");
    bool intact = receipt != NULL || !inputs || !json_object_object_length(inputs);
    json_object_object_foreach(inputs, name, declaration) {
        json_object *sealed = f_field(f_field(receipt, "files"), name);
        const char *bound = f_string(declaration, "sha256"), *recorded = f_string(sealed, "sha256");
        char path[F_PATH], digest[65];
        if (!intact) break;
        intact = recorded && snprintf(path, sizeof(path), "%s/artifacts/%s", run, name) < (int)sizeof(path) &&
            !f_sha256_file(path, digest) && !strcmp(digest, recorded) && (!bound || !strcmp(bound, recorded));
    }
    json_object_put(receipt);
    return intact;
}
/* The commit the run's heads start from must be the one the plan was compiled at. */
static bool approved_base(const char *run, json_object *compiled) {
    const char *commit = f_string(f_field(compiled, "source"), "commit");
    char *base = f_read_line(run, "base-commit", 128);
    bool equal = base && commit && !strcmp(base, commit);
    free(base);
    return equal;
}
static void source_warning(const char *run, json_object *compiled) {
    json_object *source = f_field(compiled, "source");
    const char *root = f_string(source, "root"), *commit = f_string(source, "commit");
    char path[F_PATH], line[256];
    char *argv[] = {"rev-parse", "HEAD", NULL};
    struct f_capture cap = {0};
    if (!root || !commit || f_path(path, sizeof(path), run, "plan-warnings") || !access(path, F_OK)) return;
    if (!task_git(root, argv, &cap) && cap.out && strncmp(cap.out, commit, strlen(commit))) {
        cap.out[strcspn(cap.out, "\r\n")] = '\0';
        (void)snprintf(line, sizeof(line), "source_moved\t%.64s\t%.64s\n", commit, cap.out);
        (void)f_write(path, line, strlen(line), false);
    }
    f_capture_free(&cap);
}

int plan_run_guard(const char *run, bool record) {
    char path[F_PATH];
    json_object *compiled = f_path(path, sizeof(path), run, "compiled.json") ? NULL : plan_read(path);
    json_object *data = f_path(path, sizeof(path), run, "data.json") ? NULL : plan_read(path);
    json_object *digests = guard_digests(run), *recorded = NULL;
    int status = -1;
    if (!accepted_artifact(run, compiled) || !data || !json_object_equal(data, f_field(compiled, "data")) || !digests ||
        !copied_inputs(run, compiled) || !approved_base(run, compiled)) goto done;
    if (record) status = task_write_json(run, GUARD_RECORD, digests, true);
    else if ((recorded = task_read_record(run, GUARD_RECORD)) && json_object_equal(recorded, digests)) status = 0;
    if (!status && !record) source_warning(run, compiled);
done:
    json_object_put(recorded); json_object_put(digests); json_object_put(data); json_object_put(compiled);
    return status;
}
