#include "fleet/planning/planning.h"
#include "fleet/away/away.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_status.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

#define HELP "run hydra plan --help"

static int answered(json_object *answer) {
    int status = answer ? f_emit(answer) : 0;
    json_object_put(answer);
    return status;
}
static int schema(const struct f_caller *by, int argc, char **argv) {
    static const char *const lines[] = {
#include "short_schema.inc"
    };
    (void)argv;
    if (argc) return f_say_no(by, "invalid_arguments", "run hydra plan schema", "schema takes no arguments") ? 0 : 1;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) fputs(lines[i], stdout);
    return 0;
}
/* The computers a plan can run on, for whoever writes one. */
static int hosts(const struct f_caller *by, int argc, char **argv) {
    char id[64], root[F_PATH], *words[4] = {(char *)"away-hosts", root};
    if (!f_project_id(id)) return f_say_no(by, "not_initialized", "run hydra init", "Hydra project identity is unavailable") ? 0 : 1;
    f_project_root(id, root);
    if (!f_record_directory(root, ".") && !f_project_checkout(root)) return 1;
    if (argc) words[2] = argv[0];
    return answered(away_hosts_cli(argc + 2, words));
}
static int review(const struct f_caller *by, int argc, char **argv) {
    char run[F_PATH], id[64], project[F_PATH]; const char *name = ""; bool json = false;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) json = true;
        else if (!plan_one_name(by, &name, argv[i], "run")) return 1;
    }
    if (!plan_run_find(run, name)) return 1;
    f_git_isolate_config();
    f_record_copy(run, "project-id", id, sizeof(id));
    if (f_format(project, sizeof(project), "%s/projects/%s", f_state_root(), id)) return 1;
    return answered(plan_review_text_cli(json ? 4 : 3, (char *[]){(char *)"review-text", run, project, (char *)"--json", NULL}));
}
static int propose(const struct f_caller *by, int argc, char **argv) { (void)by; return plan_propose(argc, argv); }
static int status(const struct f_caller *by, int argc, char **argv) { (void)by; return plan_status_command(argc, argv); }

int plan_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(const struct f_caller *by, int argc, char **argv); } actions[] = {
        {"show", plan_show}, {"approve", plan_approve}, {"status", status}, {"decide", plan_decide}, {"review", review}, {"hosts", hosts}, {"policy", plan_policy}, {"schema", schema}, {"propose", propose}};
    const struct f_caller by = {.command = "plan"};
    for (size_t i = 0; argc && i < sizeof(actions) / sizeof(actions[0]); i++) if (!strcmp(argv[0], actions[i].name)) return actions[i].run(&by, argc - 1, argv + 1);
    if (!argc) return f_say_no(&by, "invalid_arguments", HELP, "name an action, such as show") ? 0 : 1;
    return f_say_no(&by, "invalid_arguments", HELP, "unknown plan command '%s'", argv[0]) ? 0 : 1;
}
