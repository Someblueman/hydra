#define _XOPEN_SOURCE 700
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_expansion.h"
#include "fleet/runs/runs.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/task/task.h"
#include "fleet/workflow/run_status.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* --- the plan's part of a run's record --- */

/* Copies a file of another record; true when that has none. */
static bool copy(const struct run_record *record, const char *from, const char *name, const char *as) {
    char path[F_PATH], *text; bool copied;
    if (f_path(path, sizeof(path), from, name)) return false;
    if (f_present(path) == F_MISSING) return true;
    text = f_read(path, F_LIMIT); copied = text && run_put_file(record, as, text);
    free(text);
    return copied;
}
static bool put_table(const struct run_record *record, const char *name, json_object *compiled, int (*print)(json_object *compiled, FILE *out)) {
    char path[F_PATH]; FILE *out; bool written;
    if (!run_put_file(record, name, "") || f_path(path, sizeof(path), record->directory, name) || !(out = fopen(path, "w"))) return false;
    written = !print(compiled, out);
    return !fclose(out) && written;
}
static bool put_limits(const struct run_record *record, json_object *plan) {
    json_object *envelope = f_field(plan, "envelope"); const char *head = plan_result_head(plan); char rounds[32], deadline[32];
    /* Repair rounds are a part of schema 2; a run without any never enters them. */
    long repairs = f_number_is(plan, "schema_version", 2) ? json_object_get_int(f_field(envelope, "repair_budget")) : 0;
    long long end = (long long)time(NULL) + json_object_get_int(f_field(envelope, "timeout_seconds"));
    return envelope && !f_format(rounds, sizeof(rounds), "%ld", repairs) && !f_format(deadline, sizeof(deadline), "%lld", end) &&
        (!head || run_put(record, "result-head", head)) && run_put(record, "plan-repair-budget", rounds) && run_put(record, "plan-deadline", deadline);
}
/* The launch's planning conversation travels with the run, and so does why a
 * plan for any computer stayed here (lib/plan_away.sh). A plan that runs on
 * another computer is kept as it was approved, whose digest names it to the user. */
static bool put_launch(const struct run_record *record, const char *launch) {
    static const char *const names[] = {"planning-head", "planning-instance", "planning-branch", "epic", "placed"}; char away[F_PATH];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!copy(record, launch, names[i], names[i])) return false;
    if (!f_record_directory(launch, "away")) return true;
    return !f_path(away, sizeof(away), launch, "away") && f_record_make(record->directory, "away") &&
        copy(record, launch, "compiled.json", "away/compiled.json") && copy(record, away, "host", "away/host") && copy(record, away, "plan", "away/plan");
}
/* The round names its run in a file that is made once: a round never gets two. */
static bool put_round(const struct run_record *record, const char *round) {
    char path[F_PATH], line[80]; int file; bool written;
    if (!copy(record, round, "expansion.json", "plan-expansion.json") || f_path(path, sizeof(path), round, "run-id") || f_format(line, sizeof(line), "%s\n", record->id)) return f_say_failed(record->caller);
    if ((file = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600)) < 0)
        return f_say_no(record->caller, "round_ran", "expand the plan again for another round", "this expansion round already has a run; a version executes once");
    written = !f_write_all(file, line, strlen(line));
    return (!close(file) && written) || f_say_failed(record->caller);
}
bool run_put_plan(const struct run_record *record, const struct run_plan *plan) {
    bool written = !task_write_json(record->directory, "compiled.json", plan->compiled, false) && run_put(record, "plan-accepted", plan->accepted) &&
        put_table(record, "plan-roles.tsv", plan->compiled, plan_roles) && put_table(record, "plan-hooks.tsv", plan->compiled, plan_hooks) &&
        put_limits(record, f_field(plan->compiled, "plan")) && (!plan->launch || put_launch(record, plan->launch)) && !plan_run_guard(record->directory, true);
    if (!written) return f_say_failed(record->caller);
    return !plan->round || put_round(record, plan->round);
}

/* --- hydra workflow plan run --- */

/* Whether an answer is good; it says itself why it is not. */
static bool passed(json_object *answer) {
    bool good = json_object_get_boolean(f_field(answer, "ok"));
    if (!good) fprintf(stderr, "%s\n", json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    json_object_put(answer);
    return good;
}
/* An admitted round runs once, with the digest it was admitted with. */
static bool bind_round(const struct f_caller *caller, const char *file, struct run_plan *plan, char round[F_PATH]) {
    char runs[F_PATH], path[F_PATH], *slash;
    if (f_copy(round, F_PATH, file)) return false;
    if ((slash = strrchr(round, '/'))) *slash = '\0'; else round[0] = '.', round[1] = '\0';
    if (!f_record_file(round, "expansion.json")) return true;
    if (!run_status_runs(runs, caller->command, caller->json) || !passed(px_bind(round, plan->accepted, runs))) return false;
    /* It names a run that was never published: no work started. */
    if (f_path(path, sizeof(path), round, "run-id") || (f_present(path) != F_MISSING && unlink(path))) return f_say_failed(caller);
    plan->round = round;
    return true;
}
static bool heads_new(const struct f_caller *caller, json_object *compiled) {
    json_object *steps = f_field(f_field(compiled, "plan"), "steps"); struct f_head head;
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        const char *branch = f_string(f_field(json_object_array_get_idx(steps, i), "args"), "branch");
        if (branch && f_head_of_branch(branch, &head)) return f_say_no(caller, "head_exists", "use fresh head names in a newly compiled and accepted plan", "durable head state exists for %s", branch);
    }
    return true;
}
/* Admission compares the environment with the one the artifact was compiled in,
 * and hydra-fleet compiles with LC_ALL=C (main.c). The run itself, which comes
 * after, keeps the caller's locale for the agents it starts. */
static bool admitted(const struct run_plan *plan, const char *root, const char *stage) {
    const char *locale = getenv("LC_ALL"); char *before = locale ? strdup(locale) : NULL; bool good;
    if (locale && !before) return false;
    good = !setenv("LC_ALL", "C", 1) && passed(plan_admit(plan->compiled, root, plan->accepted, stage));
    if (before ? setenv("LC_ALL", before, 1) : unsetenv("LC_ALL")) good = false;
    free(before);
    return good;
}
static int run_admitted(const struct f_caller *caller, struct run_plan *plan, const char *root) {
    const char *parent = getenv("TMPDIR"); char stage[F_PATH], file[F_PATH]; int status = 1;
    if (f_format(stage, sizeof(stage), "%s/hydra-plan.XXXXXX", parent && *parent ? parent : "/tmp") || !mkdtemp(stage)) return f_say_failed(caller) ? 0 : 1;
    plan->stage = stage;
    if (admitted(plan, root, stage) && heads_new(caller, plan->compiled) && !f_path(file, sizeof(file), stage, "workflow.yml"))
        status = run_start(caller, file, plan);
    if (f_present(stage) != F_MISSING) (void)f_remove_tree(stage);
    return status;
}
int run_plan_command(int argc, char **argv) {
    char *git[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *root, round[F_PATH]; int status = 1;
    struct f_caller caller = {.command = "workflow plan", .json = f_wants_json(argc, argv)}; struct run_plan plan = {0};
    if ((argc != 3 && argc != 5) || strcmp(argv[1], "--accept") || (argc == 5 && strcmp(argv[3], "--launch")))
        return f_say_no(&caller, "acceptance_required", "review workflow plan show and accept its exact digest", "run requires <compiled.json> --accept <sha256>") ? 0 : 1;
    plan.accepted = argv[2]; plan.launch = argc == 5 ? argv[4] : NULL;
    /* Who launched it was asked when the launch began. */
    if (!plan.launch && !f_by_user(&caller, "run a plan", "approve it from your own terminal with hydra plan approve, or in the control centre")) return 1;
    /* Nor do the run's own agents get the override. */
    (void)unsetenv("HYDRA_PLAN_ALLOW_AGENT");
    if (!f_caller_project(&caller) || !(root = f_answer_line(git))) return 1;
    if (bind_round(&caller, argv[0], &plan, round)) {
        plan.compiled = plan_read(argv[0]);
        status = run_admitted(&caller, &plan, root);
        json_object_put(plan.compiled);
    }
    free(root);
    return status;
}
