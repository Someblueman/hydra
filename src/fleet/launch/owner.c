#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/away/away.h"
#include "fleet/plan/plan.h"
#include "fleet/runs/runs.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/locale.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* The process that owns a launch. It has no terminal: what it says goes to
 * the launch's owner.log, and the user reads the reason in its status. */

struct owner {
    struct f_caller caller; struct launch launch;
    char root[F_PATH];                       /* the epic's worktree, or "" */
    char plan[F_PATH], digest[65];           /* what runs here */
};
static bool refuse(const char *why) { printf("Launch refused: %s\n", why); return false; }

/* The head that proposed the plan has to be the one that is there now, and its
 * draft not one that the user sent back. */
static bool bind(struct owner *owner, const char *id, const char *instance) {
    char head[F_PATH], planning[F_PATH], branch[512], *part; const char *given = getenv("HYDRA_EPIC_PART"); bool carried = given && *given, saved;
    if (f_format(head, sizeof(head), "%s/heads/%s", owner->caller.records, id) || f_path(planning, sizeof(planning), head, "planning")) return false;
    if (!f_record_is(head, "current-instance", instance)) return refuse("the planning head instance is no longer current.");
    /* A plan the epic carries is not the draft of the head that proposed it. */
    if (!carried && plan_head_returned(planning)) return refuse("this proposal was returned for changes.");
    if (!carried && (part = plan_head_epic(head))) {
        saved = f_record_put(owner->launch.directory, "epic", part);
        free(part);
        if (!saved) return false;
        if (!plan_epic_root(head, owner->root)) return refuse("the worktree of this epic is not available.");
    }
    f_record_copy(head, "branch", branch, sizeof(branch));
    return f_record_put(owner->launch.directory, "planning-head", id) && f_record_put(owner->launch.directory, "planning-instance", instance) &&
        f_record_put(owner->launch.directory, "planning-branch", branch);
}
static bool take_plan(struct owner *owner) {
    char *text = malloc(PLAN_LIMIT + 1); size_t size; bool saved;
    if (f_path(owner->plan, sizeof(owner->plan), owner->launch.directory, "compiled.json") || f_copy(owner->digest, sizeof(owner->digest), owner->launch.digest)) { free(text); return false; }
    saved = text && !f_read_fd(STDIN_FILENO, text, PLAN_LIMIT, &size) && !f_write(owner->plan, text, size, false);
    free(text);
    return saved || refuse("the compiled plan could not be read.");
}
static bool passed(json_object *problem) {
    bool good = !problem;
    if (problem) puts(json_object_to_json_string_ext(problem, JSON_C_TO_STRING_PLAIN));
    json_object_put(problem);
    return good;
}
/* The run that follows the plan on another computer runs here in its place. */
static bool follow(struct owner *owner, json_object *compiled, const char *host, const char *root) {
    char away[F_PATH];
    return !f_path(away, sizeof(away), owner->launch.directory, "away") && f_record_make(owner->launch.directory, "away") && f_record_put(away, "host", host) &&
        f_record_put(away, "plan", owner->launch.digest) && !f_path(owner->plan, sizeof(owner->plan), away, "run.json") &&
        passed(away_follow(compiled, host, root, owner->plan, owner->digest));
}
static bool settle(struct owner *owner, json_object *compiled, const char *host) {
    char *git[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *root = f_answer_path(git), runs[F_PATH], *place = NULL; bool settled;
    if (!root || f_path(runs, sizeof(runs), owner->caller.records, "workflows/runs")) { free(root); return refuse("this is not a Git repository."); }
    settled = passed(away_choose(&(struct away_wish){.compiled = compiled, .host = host, .source = root, .runs = runs}, &place));
    if (settled) settled = !strncmp(place, "local\t", 6) ? f_record_put(owner->launch.directory, "placed", place + 6) : follow(owner, compiled, place, root);
    free(place); free(root);
    return settled;
}
/* HYDRA_PLAN_HOST says what the plan's own host would, when a computer was
 * chosen before. */
static bool place(struct owner *owner) {
    json_object *compiled = plan_read(owner->plan); const char *host = getenv("HYDRA_PLAN_HOST"); bool placed;
    if (!host || !*host) host = away_host(f_field(compiled, "plan"));
    if (host && (!strcmp(host, "-") || !strcmp(host, "local"))) host = NULL;
    placed = (compiled || refuse("the compiled plan is not valid.")) && (!host || settle(owner, compiled, host));
    json_object_put(compiled);
    return placed;
}
static bool prepare(struct owner *owner, int argc, char **argv) {
    const char *part = getenv("HYDRA_EPIC_PART");
    return f_by_user(&owner->caller, "launch a plan", "approve it from your own terminal with hydra plan approve, or in the control centre") &&
        (argc != 3 || bind(owner, argv[1], argv[2])) && take_plan(owner) &&
        (!part || !*part || f_record_put(owner->launch.directory, "epic", part)) && (!*owner->root || !chdir(owner->root)) && place(owner);
}

/* The run is driven by a child: whatever ends it, the launch says so. */
static int drive(struct owner *owner) {
    static const char *const names[] = {"HYDRA_PLAN_ALLOW_AGENT", "HYDRA_EPIC_PART", "HYDRA_PLAN_HOST"};
    char *argv[] = {owner->plan, (char *)"--accept", owner->digest, (char *)"--launch", owner->launch.directory, NULL}; pid_t driver; int status;
    /* What was for this launch, the run's own agents must not have. */
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) (void)unsetenv(names[i]);
    (void)fflush(NULL);
    if ((driver = fork()) < 0) return 1;
    if (!driver) { status = run_plan_command(5, argv); (void)fflush(NULL); _exit(status); }
    while (waitpid(driver, &status, 0) < 0) if (errno != EINTR) return 1;
    return f_exit_code(status);
}
static bool to_log(const struct launch *launch) {
    char path[F_PATH]; int file; bool done;
    if (f_path(path, sizeof(path), launch->directory, "owner.log") || (file = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600)) < 0) return false;
    (void)fflush(NULL);
    done = dup2(file, STDOUT_FILENO) >= 0 && dup2(file, STDERR_FILENO) >= 0;
    close(file);
    return done;
}
static int end(const struct owner *owner, const char *state, int status) {
    (void)fflush(NULL);
    if (status) launch_explain(&owner->launch);
    if (!strcmp(state, "finished") && !f_record_put_number(owner->launch.directory, "exit-code", status)) return 1;
    return f_record_put(owner->launch.directory, "state", state) ? status : 1;
}
int launch_owner(int argc, char **argv) {
    struct owner owner = {.caller = {.command = "workflow plan"}}; bool ready;
    if ((argc != 1 && argc != 3) || strlen(argv[0]) != 64 || (argc == 3 && (!f_id(argv[1]) || !f_id(argv[2])))) return 2;
    if (!f_caller_project(&owner.caller) || !launch_find(&owner.launch, argv[0]) || !launch_make(&owner.launch) || !to_log(&owner.launch) ||
        !f_record_put(owner.launch.directory, "state", "starting")) return 1;
    ready = f_locale_c() && prepare(&owner, argc, argv);
    if (!f_locale_back() || !ready) return end(&owner, "failed", 1);
    return end(&owner, "finished", drive(&owner));
}
