#define _XOPEN_SOURCE 700
#include "fleet/centre/centre.h"
#include "fleet/head/helper.h"
#include "fleet/runs/runs.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/workflow/run_status.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* --- the words of the command --- */

/* What each word of hydra workflow becomes. Where the word is kept, the
 * command it becomes does more than one thing. */
static const struct { const char *word, *command; bool keep; } words[] = {
    {"run", "workflow-run", true}, {"resume", "workflow-run", true}, {"cancel", "workflow-run", true}, {"replay", "workflow-run", true},
    {"list", "workflow-definition", true}, {"show", "workflow-definition", true}, {"validate", "workflow-definition", true}, {"dry-run", "workflow-definition", true},
    {"requests", "workflow-answers", true}, {"decide", "workflow-answers", true},
    {"status", "workflow-status", false}, {"plan", "plan-expert", false}, {"--workspace-control", "workspace-control", false}};
/* The words after plan that start something or ask about it. */
static const struct { const char *word, *command, *then; } plans[] = {
    {"run", "workflow-plan-run", "plan"}, {"--workspace-owner", "plan-launch", "owner"}, {"--workspace-status", "plan-launch", "status"}};

static void plan_words(int *argc, char ***argv) {
    for (size_t i = 0; *argc > 2 && i < sizeof(plans) / sizeof(plans[0]); i++) {
        if (strcmp((*argv)[2], plans[i].word)) continue;
        (*argv)[1] = (char *)plans[i].command; (*argv)[2] = (char *)plans[i].then;
        return;
    }
}
static void review_words(int *argc, char ***argv) {
    int count = *argc - 3; bool data = !strcmp((*argv)[2], "review-data"), exact = count == 13 || count == 14;
    if (!exact && (data || (count != 5 && count != 6))) return;
    f_git_isolate_config();
    ++*argv; --*argc;
    (*argv)[1] = (char *)(data ? "workflow-review-data" : "workflow-review");
}
static void drop_word(int *argc, char ***argv, const char *command) { ++*argv; --*argc; (*argv)[1] = (char *)command; }
void centre_words(int *argc, char ***argv) {
    const char *word = *argc > 2 ? (*argv)[2] : "";
    if (*argc < 2) return;
    if (!strcmp((*argv)[1], "tui") && tui_wants_data(*argc - 2, *argv + 2)) (*argv)[1] = (char *)"tui-data";
    if (strcmp((*argv)[1], "workflow")) return;
    if (!strcmp(word, "review") || !strcmp(word, "review-data")) { review_words(argc, argv); return; }
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (strcmp(word, words[i].word)) continue;
        if (words[i].keep) (*argv)[1] = (char *)words[i].command; else drop_word(argc, argv, words[i].command);
        if (!strcmp(word, "plan")) plan_words(argc, argv);
        return;
    }
}

/* --- the run of a plan --- */

/* The run is driven by a process of its own, which goes on when this one is
 * killed. A key of the terminal reaches both, and the run answers it. */
int workflow_plan_run_command(int argc, char **argv) {
    struct sigaction ours = {.sa_handler = SIG_IGN}, before; pid_t pid = fork(); int status;
    if (!pid) return run_command(argc, argv);
    if (pid < 0) return 1;
    (void)sigemptyset(&ours.sa_mask); (void)sigaction(SIGINT, &ours, &before);
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 1;
    (void)sigaction(SIGINT, &before, NULL);
    return f_exit_code(status);
}

/* --- an action from the control centre --- */

static int control_run(const char *const words[]) {
    char *argv[9] = {(char *)f_hydra, (char *)"workflow"}; size_t at = 2;
    for (size_t i = 0; words[i] && at < 8; i++) argv[at++] = (char *)words[i];
    return helper_run(argv);
}
/* An answer is taken up by the run's driver, which may still be letting go of
 * it, or by a new one. Whoever does it removes the file. */
static int control_continue(const char *directory, const char *run) {
    for (int tries = 0; f_record_file(directory, "approval-wake") && f_record_is(directory, "state", "waiting-approval"); tries++) {
        if (tries == 30) return 1;
        if (!run_owner_active(directory)) (void)control_run((const char *const[]){"resume", run, NULL});
        if (f_record_file(directory, "approval-wake")) f_pause(1000);
    }
    return 0;
}
/* The log is private; the steps of a run that goes on keep the user's umask. */
static bool control_log(const char *directory) {
    char path[F_PATH]; int in, out; bool good;
    if (f_path(path, sizeof(path), directory, "workspace-controls.log")) return false;
    in = open("/dev/null", O_RDONLY); out = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    good = in >= 0 && out >= 0 && dup2(in, STDIN_FILENO) >= 0 && dup2(out, STDOUT_FILENO) >= 0 && dup2(out, STDERR_FILENO) >= 0;
    if (in > STDERR_FILENO) (void)close(in);
    if (out > STDERR_FILENO) (void)close(out);
    return good;
}
static bool control_known(const char *action, const char *request) {
    if (!strcmp(action, "resume") || !strcmp(action, "cancel") || !strcmp(action, "continue")) return !strcmp(request, "-");
    return (!strcmp(action, "approve") || !strcmp(action, "reject")) && f_id(request);
}
int workflow_control_command(int argc, char **argv) {
    char runs[F_PATH], directory[F_PATH], stamp[32]; const char *run = argv[0], *action, *request; time_t now = time(NULL); int status;
    if (argc != 3 || !f_id(run) || !control_known(argv[1], argv[2])) return 2;
    action = argv[1]; request = argv[2];
    if (!run_status_runs(runs, "workflow", false) || !f_record_directory(runs, run) || f_path(directory, sizeof(directory), runs, run) || !control_log(directory)) return 1;
    if (!strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", gmtime(&now))) return 1;
    printf("\n%s: %s run=%s request=%s\n", stamp, action, run, request);
    if (!strcmp(action, "continue")) status = control_continue(directory, run);
    else if (!strcmp(request, "-")) status = control_run((const char *const[]){action, run, NULL});
    else status = control_run((const char *const[]){"decide", run, request, action, "--by", "workspace", NULL});
    printf("Control finished: exit %d\n", status);
    return status;
}

/* --- the rest --- */

static int usage(void) {
    static const char *const lines[] = {
        "list", "show <id|path>", "validate <id|path>", "dry-run <id|path>", "run <id|path>",
        "review <project> <run> <step> <attempt> <revision> [references-json]",
        "review[-data] KIND PROJECT HOST TASK RUN STEP ATTEMPT HEAD INSTANCE REQUEST BINDING REVISION_SHA256 IDENTITY_SHA256 [REFERENCES_JSON]",
        "plan --help", "statistics-data", "statistics-json", "statistics-compare <left.tsv> <right.tsv> [--format json|text]", "attention --json",
        "attention-seen list | mark IDENTITY REVISION | clear IDENTITY", "status <run-id> [--json]", "cancel <run-id>", "resume <run-id>", "replay <run-id>",
        "requests <run-id> [--json]", "decide <run-id> <request-id> approve|reject [--by <label>]"};
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) printf("%s hydra workflow %s\n", i ? "      " : "Usage:", lines[i]);
    return 0;
}
static int plain(int (*print)(void), int argc) { return argc ? 2 : print(); }
static int attention_json(int argc, char **argv) {
    if (argc == 1 && !strcmp(argv[0], "--json")) return attention_print(true);
    return f_refuse(true, "workflow attention", "invalid_arguments", "attention requires --json", "run hydra workflow --help");
}
static int attention_rows(void) { return attention_print(false); }
static int review_refused(bool json) {
    (void)f_refuse(json, "workflow", "review_invalid_arguments", "review requires PROJECT RUN STEP ATTEMPT REVISION or the exact 13-field selection, plus optional REFERENCES_JSON",
        "supply the exact selected identity from workflow attention");
    return 2;
}
static int unknown(bool json, const char *action) {
    struct hydra_text text = {0}; char *message;
    hydra_text_format(&text, "unknown workflow command '%s'", action); message = hydra_text_take(&text);
    (void)f_refuse(json, "workflow", "invalid_arguments", message ? message : "unknown workflow command", "run hydra workflow --help");
    free(message);
    return 1;
}
static int evidence(int argc, char **argv) { return argc == 2 ? evidence_print(argv[0], argv[1]) : 2; }
int workflow_command(int argc, char **argv) {
    static const struct { const char *name; int (*print)(void); } readings[] = {{"tui-data", runs_print}, {"--workspace-links", runs_links_print},
        {"statistics-data", statistics_print}, {"statistics-json", statistics_json_print}, {"attention-data", attention_rows}};
    static const struct { const char *name; int (*run)(int argc, char **argv); } others[] = {{"attention", attention_json}, {"attention-seen", seen_command}, {"--workspace-evidence", evidence}, {"statistics-compare", statistics_compare}};
    const char *action = argc ? argv[0] : ""; bool json = f_json_requested(argc, argv);
    if (!*action) { (void)usage(); return 1; }
    if (!strcmp(action, "-h") || !strcmp(action, "--help")) return usage();
    argc--; argv++;
    for (size_t i = 0; i < sizeof(readings) / sizeof(readings[0]); i++) if (!strcmp(action, readings[i].name)) return plain(readings[i].print, argc);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) if (!strcmp(action, others[i].name)) return others[i].run(argc, argv);
    if (!strcmp(action, "review")) return review_refused(json);
    return !strcmp(action, "review-data") ? 2 : unknown(json, action);
}
