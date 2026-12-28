#include "fleet/approval/approval.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static bool write_answer(const struct approval_request *request, const char *answer, const char *by, const char *stage) {
    return f_record_put(stage, "request-id", request->id) && f_record_put(stage, "action", answer) && f_record_put(stage, "binding-hash", request->digest) &&
        f_record_put(stage, "source", "local-cli") && f_record_put_number(stage, "principal-uid", (int64_t)geteuid()) && f_record_put(stage, "actor-label", by) &&
        f_record_put_number(stage, "decided-at", time(NULL));
}
/* An answer that was recorded stands; the same one again is no mistake. */
static bool answered(const struct approval_request *request, const char *answer) {
    return f_record_is(request->directory, "decision/action", answer) && f_record_is(request->directory, "decision/binding-hash", request->digest);
}
static bool record_answer(struct approval_run *run, const struct approval_request *request, const char *answer, const char *by) {
    char stage[F_PATH], place[F_PATH], more[64];
    if (f_format(stage, sizeof(stage), "%s/.decision.XXXXXX", request->directory) || f_path(place, sizeof(place), request->directory, "decision") ||
        f_format(more, sizeof(more), " action=%s source=local-cli", answer) || !mkdtemp(stage)) return false;
    /* The rename fails when an answer was recorded meanwhile. */
    if (!write_answer(request, answer, by, stage) || rename(stage, place)) {
        (void)f_remove_tree(stage);
        return answered(request, answer);
    }
    return approval_event(run, request, "approval.decided", more);
}
static bool open_question(const struct approval_run *run, const struct approval_request *request) {
    char step[F_PATH]; bool same;
    return approval_step(run, request->step, step) && f_record_is(step, "request-id", request->id) && f_record_is(step, "state", "waiting-approval") &&
        approval_same(run, request, &same) && same && !approval_over(request);
}
bool approval_answer(struct approval_run *run, const char *id, const char *answer, const char *by) {
    struct approval_request request; char lock[256]; bool done = false;
    if ((strcmp(answer, "approve") && strcmp(answer, "reject")) || !approval_load(run, id, &request) || strchr(request.step, '/') ||
        !approval_lock_name(run, request.step, lock) || !f_lock(lock, "workflow approval decision")) return false;
    if (open_question(run, &request))
        done = f_record_has(request.directory, "decision") ? answered(&request, answer) : record_answer(run, &request, answer, by);
    f_unlock(lock);
    return done;
}

/* Where the owner of the run works: the project's repository. */
static bool repository(const struct approval_run *run, char root[F_PATH]) {
    char project[64], records[F_PATH], *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *here; bool found;
    f_record_copy(run->directory, "project-id", project, sizeof(project));
    if (f_format(records, sizeof(records), "%s/projects/%s", f_state_root(), project)) return false;
    f_record_copy(records, "repo-root", root, F_PATH);
    if (*root && wdr_is_dir(root)) return true;
    here = f_answer_line(argv); found = here && *here && !f_copy(root, F_PATH, here);
    free(here);
    return found;
}
bool approval_wake(struct approval_run *run) {
    static const char *const callers[] = {"HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_WORKFLOW_STEP", "HYDRA_PLAN_ALLOW_AGENT"};
    const char *name = strrchr(run->directory, '/'); char root[F_PATH]; int input; pid_t owner;
    char *argv[] = {(char *)f_hydra, (char *)"workflow", (char *)"--workspace-control", (char *)(name ? name + 1 : run->directory), (char *)"continue", (char *)"-", NULL};
    if (!f_record_has(run->directory, "compiled.json")) return true;
    /* A driver that is still working finds this file; otherwise the run needs
     * an owner of its own. */
    if (!f_record_put_number(run->directory, "approval-wake", time(NULL))) return false;
    if (!f_record_is(run->directory, "state", "waiting-approval")) return true;
    if (!repository(run, root) || (input = open("/dev/null", O_RDONLY)) < 0) return false;
    /* It works for the run, not for the head that this was called from. */
    for (size_t i = 0; i < sizeof(callers) / sizeof(callers[0]); i++) (void)unsetenv(callers[i]);
    owner = f_detach(root, input, argv);
    close(input);
    return owner > 0;
}
