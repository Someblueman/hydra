#include "fleet/planning/planning.h"
#include "fleet/plan/plan.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/run_status.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* hydra workflow plan: each step of planning by itself, with the full schema. */

#define HELP "run hydra workflow plan --help"

static int usage(void) {
    static const char text[] =
        "Usage: hydra workflow plan schema\n"
        "       hydra workflow plan propose <draft.json> [--branch <head>] [--asset NAME=FILE]...\n"
        "       hydra workflow plan proposal <head> [--local-policy | --return <feedback>]\n"
        "       hydra workflow plan validate <plan.json> <policy.json> [--assets-dir <dir>]\n"
        "       hydra workflow plan compile <plan.json> <policy.json> <new-output.json> [--head <head>] [--assets-dir <dir>]\n"
        "       hydra workflow plan show <compiled.json> [--json]\n"
        "       hydra workflow plan obligations <compiled.json> [--json]\n"
        "       hydra workflow plan explain <compiled.json> [--estimates <estimates.json>]\n"
        "       hydra workflow plan compare <left.json> <right.json> [--estimates <estimates.json>]\n"
        "       hydra workflow plan evaluate <left.json> <right.json> [--estimates <estimates.json>]\n"
        "       hydra workflow plan observed <run-id>\n"
        "       hydra workflow plan decision record <head> --select <compiled.json> <reason> [--reject <compiled.json> <reason>]... [--estimates <estimates.json>] [--json]\n"
        "       hydra workflow plan decision list <head> [--json]\n"
        "       hydra workflow plan decision show <head> <decision-id> [--json]\n"
        "       hydra workflow plan expand <head> --run <run-id> [--proposal <expansion.json>] [--json]\n"
        "       hydra workflow plan run <compiled.json> --accept <sha256>\n"
        "       hydra workflow plan result <run-id>\n"
        "       hydra workflow plan check-definition <compiled.json> <check-id>\n"
        "       hydra workflow plan check-recipe <compiled.json> <check-id>\n"
        "propose exits 0 when the revision it published passes the project's plan policy,\n"
        "3 when the revision is published but fails it, and 4 when it is published but\n"
        "could not be checked; any other failure (1, or 2 for usage) published nothing.\n"
        "Compile from the source repository. Keep compiled output outside it.\n"
        "Plans carry inline agent prompts and --asset files in the compiled artifact;\n"
        "nothing needs to be committed to the source to plan.\n"
        "Execution uses the existing workflow status, cancel and resume commands.\n"
        "evaluate separates decomposition, fixed-graph scheduling and placement; observed turns\n"
        "a run's recorded step durations into an estimates file; decisions replay their comparison.\n"
        "expand admits a bounded hydra-plan-expansion-1 proposal over a finished run as a new version;\n"
        "each round runs through plan run with its own exact digest and never enlarges the policy.\n";
    fputs(text, stdout);
    return 0;
}
int plan_operation(char *const words[]) {
    int count = 0; json_object *answer; int status;
    while (words[count]) count++;
    if (!(answer = plan_cli(count, (char **)words))) return 0;
    status = f_emit(answer);
    json_object_put(answer);
    return status;
}

/* --- validate and compile --- */

struct compiling { const char *plan, *policy, *output, *head, *assets; char root[F_PATH]; };
/* A head that plans a part of an epic plans from the epic's branch. */
static bool from_epic(struct compiling *wish, const struct f_caller *by) {
    struct plan_head head; char *epic; bool found = true;
    if (!plan_head_load(&head, wish->head)) return false;
    if ((epic = plan_head_epic(head.head.directory))) found = (plan_epic_root(head.head.directory, wish->root) && !chdir(wish->root)) ||
        f_say_no(by, "epic_unavailable", "see hydra epic status", "the worktree of the epic that %s plans a part of is not available", wish->head);
    free(epic);
    return found;
}
static bool compile_words(struct compiling *wish, const struct f_caller *by, bool compile, int argc, char **argv) {
    int at = compile ? 3 : 2; char *git[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *root, here[F_PATH]; bool found;
    if (argc >= at) { wish->plan = argv[0]; wish->policy = argv[1]; wish->output = compile ? argv[2] : NULL; }
    if (argc >= at + 2 && !strcmp(argv[at], "--head")) { wish->head = argv[at + 1]; at += 2; }
    /* The files a plan names come from here, never from the source checkout. */
    if (argc >= at + 2 && !strcmp(argv[at], "--assets-dir")) { wish->assets = argv[at + 1]; at += 2; }
    if (argc != at) return f_say_no(by, "invalid_arguments", HELP, "use validate <plan.json> <policy.json> or compile <plan.json> <policy.json> <new-output.json>, each with an optional --head <head> and --assets-dir <dir>, in this order");
    root = f_answer_path(git);
    found = root && !f_copy(wish->root, F_PATH, root);
    free(root);
    if (!found) return f_say_no(by, "invalid_source", "run validation from the project's main checkout", "source %s is not a Git repository", getcwd(here, sizeof(here)) ? here : ".");
    return !wish->head || from_epic(wish, by);
}
static int compile(const struct f_caller *by, int argc, char **argv) {
    struct compiling wish = {0}; json_object *answer; int status;
    if (!compile_words(&wish, by, !strcmp(argv[0], "compile"), argc - 1, argv + 1)) return 1;
    status = f_emit(answer = plan_compile_files(wish.plan, wish.policy, wish.root, wish.output, wish.assets));
    json_object_put(answer);
    return status;
}

/* --- the others --- */

static int show(const struct f_caller *by, int argc, char **argv) {
    if (argc == 2) return plan_operation((char *const[]){(char *)"preview", argv[1], NULL});
    if (argc == 3 && !strcmp(argv[2], "--json")) return plan_operation((char *const[]){(char *)"show", argv[1], NULL});
    return f_say_no(by, "invalid_arguments", HELP, "show takes one compiled plan and optionally --json") ? 0 : 1;
}
/* observed and result, of a run. */
static int of_run(const struct f_caller *by, int argc, char **argv) {
    char runs[F_PATH], run[F_PATH];
    if (argc != 2 || !f_id(argv[1])) return f_say_no(by, "invalid_arguments", HELP, "%s takes one run ID", argv[0]) ? 0 : 1;
    if (!run_status_runs(runs, by->command, by->json) || f_path(run, sizeof(run), runs, argv[1])) return 1;
    return plan_operation((char *const[]){argv[0], run, NULL});
}
static int plain(const struct f_caller *by, int argc, char **argv) { (void)by; (void)argc; return plan_operation(argv); }
static int proposal(const struct f_caller *by, int argc, char **argv) { (void)by; return plan_proposal_command(argc, argv); }
static int decision(const struct f_caller *by, int argc, char **argv) { return planning_decision(by, argc - 1, argv + 1); }
static int expand(const struct f_caller *by, int argc, char **argv) { return planning_expand(by, argc - 1, argv + 1); }

int workflow_plan_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(const struct f_caller *by, int argc, char **argv); } actions[] = {
        {"propose", proposal}, {"proposal", proposal}, {"validate", compile}, {"compile", compile}, {"show", show}, {"observed", of_run}, {"result", of_run}, {"decision", decision}, {"expand", expand},
        {"schema", plain}, {"obligations", plain}, {"explain", plain}, {"compare", plain}, {"evaluate", plain}, {"tui-data", plain}, {"check-definition", plain}, {"check-recipe", plain}};
    struct f_caller by = {.command = "workflow plan", .json = f_wants_json(argc, argv)};
    if (!argc || !strcmp(argv[0], "--help") || !strcmp(argv[0], "-h")) return usage();
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) if (!strcmp(argv[0], actions[i].name)) return actions[i].run(&by, argc, argv);
    return f_say_no(&by, "invalid_arguments", HELP, "unknown planning command '%s'", argv[0]) ? 0 : 1;
}
