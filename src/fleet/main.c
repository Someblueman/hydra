#include "fleet/pool/pool.h"
#include "fleet/schedule/schedule.h"
#include "fleet/messages/messages.h"
#include "fleet/commands/commands.h"
#include "fleet/admission/admission.h"
#include "fleet/approval/approval.h"
#include "fleet/definition/definition.h"
#include "fleet/epics/epics.h"
#include "fleet/events/events.h"
#include "fleet/exec/exec.h"
#include "fleet/pull/pull.h"
#include "fleet/reports/reports.h"
#include "fleet/sessions/sessions.h"
#include "fleet/head/head.h"
#include "fleet/head/spawn.h"
#include "fleet/head/start.h"
#include "fleet/launch/launch.h"
#include "fleet/list/list.h"
#include "fleet/centre/centre.h"
#include "fleet/claims/claims.h"
#include "fleet/gate/gate.h"
#include "fleet/integrate/integrate.h"
#include "fleet/land/land.h"
#include "fleet/planning/planning.h"
#include "fleet/profiles/profiles.h"
#include "fleet/project/project.h"
#include "fleet/settings/settings.h"
#include "fleet/state/verify.h"
#include "fleet/workflow/run_status.h"
#include "fleet/terminal/terminal.h"
#include "fleet/upkeep/upkeep.h"
#include "fleet/worktree/worktree.h"
#include "fleet/support/json.h"
#include "fleet/support/locale.h"
#include "fleet/support/files.h"
#include "fleet/transport/remote.h"
#include "fleet/transport/server.h"
#include "fleet/transport/bundle.h"
#include "fleet/cli.h"
#include "fleet/support/process.h"
#include "fleet/fleet.h"
#include "fleet/workflow/workflow_data.h"
#include "fleet/agent/agent.h"
#include "fleet/plan/plan.h"
#include "fleet/workflow/workflow_task.h"
#include "fleet/runs/runs.h"
#include "fleet/workflow/workflow_drive.h"
#include "fleet/review.h"
#include "fleet/review_task.h"
#include "fleet/setup/setup.h"
#include "fleet/wake/wake.h"
#include "fleet/waiting/waiting.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
const char *f_home, *f_hydra;
static void stopped(int signal_number) { f_stopped = signal_number; }
/* Guided remote setup commands own their human output and exit statuses. */
static bool setup_invocation(int argc, char **argv) {
    return argc >= 3 && !strcmp(argv[1], "remote") && setup_command(argv[2]);
}
static bool json_requested(int argc, char **argv) {
    int i;
    for (i = 3; i < argc; i++) if (!strcmp(argv[i], "--json")) return true;
    return false;
}
static int emit(int argc, char **argv, json_object *result) {
    if (setup_invocation(argc, argv)) return setup_emit(result, json_requested(argc, argv));
    return f_emit(result);
}
static int command_status(int argc, char **argv, json_object *result, int status) {
    if (setup_invocation(argc, argv)) return setup_exit_status(result, status);
    if (argc >= 3 && !strcmp(argv[1], "agent-run") && !strcmp(argv[2], "run") && json_object_get_boolean(f_field(result, "ok")))
        status = json_object_get_int(f_field(f_field(result, "data"), "exit_status"));
    return status;
}
/* Workflow-task exports that write TSV directly instead of a JSON envelope. */
static bool raw_workflow_task(int argc, char **argv, int *status) {
    if (argc != 4 || strcmp(argv[1], "workflow-task")) return false;
    if (!strcmp(argv[2], "metrics-tsv")) *status = wt_metrics_tsv(argv[3]);
    else if (!strcmp(argv[2], "remote-tsv")) *status = wt_remote_tsv(argv[3]);
    else return false;
    return true;
}
/* Commands that need none of the process settings below. The run driver, pool
 * workers, schedules, wakes and hooks keep the caller's locale and signal
 * dispositions. */
static bool early_command(int argc, char **argv, int *status) {
    static const struct { const char *name; int (*run)(int argc, char **argv); } commands[] = {
        {"wake", wake_main}, {"pool", pool_command}, {"schedule", schedule_command}, {"plan-launch", launch_command}, {"workflow-run", run_command},
        {"workflow-drive", wdr_main}, {"kill", kill_command}, {"doctor", doctor_command}, {"head-remove", head_remove_command}, {"resume", resume_command}, {"regenerate", regenerate_command}, {"spawn", spawn_command}, {"pr", pull_command}, {"template", template_command}, {"exec", exec_command}, {"gate", gate_command}, {"land", land_command}, {"sync", sync_command}, {"integrate", integrate_command},
        {"switch", switch_command}, {"cycle-layout", cycle_layout_command}, {"tail", tail_command}, {"broadcast", broadcast_command}, {"wait-idle", wait_idle_command}, {"group", group_command}, {"dashboard", dashboard_command}, {"dashboard-exit", dashboard_exit_command}, {"fleet-local", fleet_local_command},
        {"tui", tui_command}, {"workspace-control", workflow_control_command}, {"workflow-plan-run", workflow_plan_run_command}};
    if (argc == 2 && !strcmp(argv[1], "--version")) { puts("Hydra fleet protocol 1"); *status = 0; return true; }
    for (size_t i = 0; argc >= 2 && i < sizeof(commands) / sizeof(commands[0]); i++)
        if (!strcmp(argv[1], commands[i].name)) { *status = commands[i].run(argc - 2, argv + 2); return true; }
    return false;
}
static bool init_home(void) {
    static char home[F_PATH];
    f_home = getenv("HYDRA_HOME"); f_hydra = getenv("HYDRA_BIN_CMD");
    if (!f_home) { if (!getenv("HOME") || f_path(home, sizeof(home), getenv("HOME"), ".hydra")) return false; f_home = home; }
    if (!f_hydra) f_hydra = "hydra";
    return true;
}
static json_object *fleet_serve_cli(void) {
    json_object *request = f_read_json(NULL, F_LIMIT), *result;
    result = request ? f_serve(request) : f_error("fleet", "invalid_request", "expected one bounded JSON object");
    json_object_put(request);
    return result;
}
/* Commands that print their own answer. */
static bool printing_command(int argc, char **argv, int *status) {
    static const struct { const char *name; int (*run)(int argc, char **argv); } commands[] = {
        {"list", list_command}, {"status", status_command}, {"lifecycle", lifecycle_command}, {"wait", wait_command},
        {"admission", admission_command}, {"events", events_command}, {"event", event_command}, {"sessions", sessions_command},
        {"notify", notify_command}, {"outcome", outcome_command}, {"adapter", adapter_command},
        {"workflow-answers", workflow_answers_command}, {"workflow-approval", approval_command}, {"workflow-definition", definition_command},
        {"claim", claim_command}, {"scope", scope_command}, {"collision", collision_command}, {"context", context_command}, {"resource", resource_command},
        {"plan-proposal", plan_proposal_command}, {"workflow-status", run_status_command}, {"plan", plan_command}, {"plan-expert", workflow_plan_command}, {"epic", epic_command}, {"goal", goal_command},
        {"state-verify", state_verify_command}, {"gc", gc_command}, {"cleanup", cleanup_command}, {"worktree", worktree_command}, {"leftover-rows", leftover_rows_command}, {"du", du_command},
        {"init", init_command}, {"path", path_command}, {"agent", agent_command}, {"capabilities", capabilities_command}, {"settings-rows", settings_rows_command}, {"settings-set", settings_set_command},
        {"messages", messages_cli}, {"reply", reply_command}, {"diff", diff_command}, {"review", review_command}, {"provenance", provenance_command}, {"workflow-review-data", review_workflow_data_cli},
        {"workflow", workflow_command}, {"tui-data", tui_data_command},
    };
    for (size_t i = 0; argc >= 2 && i < sizeof(commands) / sizeof(commands[0]); i++)
        if (!strcmp(argv[1], commands[i].name)) { *status = commands[i].run(argc - 2, argv + 2); return true; }
    return false;
}
typedef json_object *(*route_fn)(int argc, char **argv);
static const struct route { const char *name, *alias; route_fn run; int skip; } routes[] = {
    {"workflow-plan", NULL, plan_cli, 2}, {"workflow-review", NULL, review_cli, 2},
    {"workflow-task", NULL, wt_cli, 2}, {"workflow-data", NULL, wd_cli, 2},
    {"agent-profile", NULL, agent_profile_cli, 2}, {"agent-run", NULL, agent_run_cli, 2},
    {"agent-view", NULL, agent_view_cli, 2}, {"remote", NULL, f_remote_cli, 2},
    {"install", "install-check", f_install_cli, 1},
};
static json_object *route_command(int argc, char **argv) {
    size_t i;
    if (argc < 2) return f_error("fleet", "invalid_input", "invoke through hydra fleet or hydra remote");
    for (i = 0; i < sizeof(routes) / sizeof(routes[0]); i++)
        if (!strcmp(argv[1], routes[i].name) || (routes[i].alias && !strcmp(argv[1], routes[i].alias)))
            return routes[i].run(argc - routes[i].skip, argv + routes[i].skip);
    if (argc == 3 && !strcmp(argv[1], "fleet") && !strcmp(argv[2], "serve")) return fleet_serve_cli();
    if (!strcmp(argv[1], "fleet")) return f_cli(argc - 2, argv + 2);
    return f_error("fleet", "invalid_input", "invoke through hydra fleet or hydra remote");
}
static int dispatch(int argc, char **argv) {
    json_object *result; int status;
    if (argc >= 2 && !strcmp(argv[1], "help")) return help_command(argc - 2, argv + 2);
    if (argc >= 2 && !strcmp(argv[1], "completion")) return completion_command(argc - 2, argv + 2);
    if (!init_home()) return 1;
    centre_words(&argc, &argv);
    if (early_command(argc, argv, &status)) return status;
    signal(SIGINT, stopped); signal(SIGTERM, stopped); signal(SIGHUP, stopped); signal(SIGPIPE, SIG_IGN);
    if (!f_locale_c()) return 1;
    if (raw_workflow_task(argc, argv, &status)) return status;
    if (printing_command(argc, argv, &status)) return status;
    result = route_command(argc, argv);
    if (!result) return f_stopped ? 128 + f_stopped : 0;
    status = emit(argc, argv, result);
    status = command_status(argc, argv, result, status);
    json_object_put(result); return status;
}
/* Standard output that could not be written is a failure of every command,
 * whatever it decided and however it printed: a JSON envelope, raw TSV, a
 * guided setup's own text or the run driver's capability line. A status that
 * already says failure is kept; success becomes 1, the status f_emit gives a
 * failed write. The reason is named unless the reader closed the pipe
 * (EPIPE): that is the reader's choice and needs no message. An error left
 * by an earlier write, with nothing more to flush, has no reason to name. */
static int output_status(int status) {
    int failed = fflush(stdout), reason = errno;
    if (!failed && !ferror(stdout)) return status;
    if (failed && reason != EPIPE) fprintf(stderr, "Error: cannot write output: %s\n", strerror(reason));
    return status ? status : 1;
}
int main(int argc, char **argv) { return output_status(dispatch(argc, argv)); }
