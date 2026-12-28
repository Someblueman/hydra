#include "fleet/messages/messages.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/support/process.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* What a run tells others. The conversation that its plan came from gets a
 * message for each event that the user should hear of, in the inbox of exactly
 * the head and instance recorded at the launch. A message never claims that the
 * agent read it, and a failure here never changes the run. */

static bool is(const char *type, const char *const types[]) { return f_listed(types, type); }
static const char *outcome(const char *type) { return strstr(type, "recovery") ? "needs recovery" : strchr(type, '.') + 1; }
/* The message about an event, to free; "" when the user need not hear of it. */
static char *notice(const char *run, const char *type, const char *step) {
    static const char *const troubles[] = {"step.failed", "step.recovery-required", "step.recovery_required", NULL},
        *const ends[] = {"run.succeeded", "run.failed", "run.cancelled", "run.recovery-required", "run.recovery_required", NULL};
    struct hydra_text text = {0};
    if (!strcmp(type, "run.created"))
        hydra_text_format(&text, "Hydra: run %s started from your approved plan. Follow it with hydra workflow status %s --json; relay progress, approval requests (hydra workflow requests %s), failures and the final result to the user. Do not execute or modify the run yourself.", run, run, run);
    else if (!strcmp(type, "approval.requested"))
        hydra_text_format(&text, "Hydra: run %s is waiting for the user's answer on step %s. Tell the user; only the user answers, in Inbox or with hydra plan decide (hydra plan status %s shows the question).", run, step, run);
    else if (is(type, troubles))
        hydra_text_format(&text, "Hydra: step %s %s in run %s. Tell the user and show hydra workflow status %s; do not retry or modify the run yourself.", step, outcome(type), run, run);
    else if (is(type, ends))
        hydra_text_format(&text, "Hydra: run %s finished: %s. Report the outcome to the user (hydra workflow plan result %s).", run, outcome(type), run);
    return hydra_text_take(&text);
}

/* The epic whose part the run is goes on once the run is over. A process of
 * its own waits for the driver to end and does that. */
static void advance_epic(const char *run) {
    static const char *const agents[] = {"HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_WORKFLOW_STEP", "HYDRA_PLAN_ALLOW_AGENT"};
    char epic[256], project[F_PATH], id[64], directory[F_PATH], root[F_PATH]; const char *slash = strrchr(run, '/'); int input;
    char *argv[] = {(char *)f_hydra, (char *)"epic", (char *)"--advance", epic, (char *)(slash ? slash + 1 : run), NULL};
    f_record_copy(run, "epic", epic, sizeof(epic)); epic[strcspn(epic, "\t")] = '\0';
    if (!*epic || epic[strspn(epic, "abcdefghijklmnopqrstuvwxyz0123456789_-")] || !f_project_directory(project, id)
        || f_format(directory, sizeof(directory), "%s/epics/%s", project, epic) || !wdr_is_dir(directory)) return;
    f_record_copy(project, "repo-root", root, sizeof(root));
    for (size_t i = 0; i < sizeof(agents) / sizeof(*agents); i++) (void)unsetenv(agents[i]);
    if ((input = open("/dev/null", O_RDONLY)) < 0) return;
    (void)f_detach(*root && wdr_is_dir(root) ? root : NULL, input, argv);
    (void)close(input);
}

/* At most this many for a run, and one for each event of each step. */
#define NOTICES 64
static bool first_time(const char *run, const char *type, const char *step, char directory[F_PATH]) {
    char all[F_PATH], key[256]; struct f_names known; bool room;
    if (f_path(all, sizeof(all), run, "planning-notices") || f_mkdirs(all) || !f_names_load(&known, all, "")) return false;
    room = known.count < NOTICES;
    f_names_free(&known);
    if (!room || f_format(key, sizeof(key), "%s.%s", type, *step ? step : "run")) return false;
    for (char *at = key; *at; at++) if (!isalnum((unsigned char)*at) && !strchr("._-", *at)) *at = '_';
    return !f_path(directory, F_PATH, all, key) && !mkdir(directory, 0700);
}
/* The branch still names the head and the instance that the plan came from. */
static bool same_conversation(const char *run, char branch[512]) {
    char id[64], instance[80]; struct f_head head;
    f_record_copy(run, "planning-head", id, sizeof(id)); f_record_copy(run, "planning-instance", instance, sizeof(instance)); f_record_copy(run, "planning-branch", branch, 512);
    return f_head_of_branch(branch, &head) && !strcmp(head.id, id) && f_record_is(head.directory, "current-instance", instance);
}
static bool tell(const char *run, const char *type, const char *step, const char *text) {
    char directory[F_PATH], branch[512], id[MESSAGE_ID], path[F_PATH];
    const struct message_draft draft = {.target = branch, .text = text, .sender = "hydra", .type = "note", .delivery = "inbox"};
    if (!first_time(run, type, step, directory)) return true;
    if (!same_conversation(run, branch)) return !f_path(path, sizeof(path), directory, "skipped-instance-changed") && !wdr_private_touch(path);
    return !message_send(&draft, id) && f_record_put(directory, "message-id", id);
}
int run_notify(const char *run, const char *step, const char *type) {
    static const char *const over[] = {"run.succeeded", "run.failed", "run.cancelled", NULL}; char id[64], *text; bool told = true;
    if (is(type, over) && f_record_file(run, "epic")) advance_epic(run);
    if (!f_record_file(run, "planning-head")) return 0;
    f_record_copy(run, "run-id", id, sizeof(id));
    text = notice(id, type, step);
    if (text && *text) told = tell(run, type, step, text);
    free(text);
    return told ? 0 : 1;
}
