#include "fleet/approval/approval.h"
#include "fleet/plan/plan_review.h"
#include "fleet/reports/reports.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void approval_open(struct approval_run *run, const char *directory) { *run = (struct approval_run){.directory = directory, .events.dir = directory}; }
bool approval_lock_name(const struct approval_run *run, const char *step, char name[256]) {
    char id[64];
    f_record_copy(run->directory, "run-id", id, sizeof(id));
    return *id && !f_format(name, 256, "workflow_approval_%s_%s", id, step);
}
bool approval_step(const struct approval_run *run, const char *step, char directory[F_PATH]) { return !f_format(directory, F_PATH, "%s/steps/%s", run->directory, step); }
bool approval_load(const struct approval_run *run, const char *id, struct approval_request *request) {
    *request = (struct approval_request){0};
    if (!f_valid_id(id, "step_") || f_copy(request->id, sizeof(request->id), id) || f_format(request->directory, F_PATH, "%s/approvals/%s", run->directory, id) ||
        f_present(request->directory) != F_FOUND) return false;
    f_record_copy(request->directory, "step-id", request->step, sizeof(request->step));
    f_record_copy(request->directory, "head", request->head, sizeof(request->head));
    f_record_copy(request->directory, "name", request->gate, sizeof(request->gate));
    f_record_copy(request->directory, "binding-hash", request->digest, sizeof(request->digest));
    f_record_copy(request->directory, "decision/action", request->answer, sizeof(request->answer));
    request->expires = f_record_number(request->directory, "expires-at");
    return *request->step && *request->head && *request->digest;
}
bool approval_over(const struct approval_request *request) { return request->expires && time(NULL) >= request->expires; }
bool approval_same(const struct approval_run *run, const struct approval_request *request, bool *same) {
    struct approval_binding now; bool bound = approval_bind(run, request->step, request->head, request->gate, &now);
    *same = bound && !strcmp(now.digest, request->digest);
    free(now.text);
    return bound;
}
bool approval_event(struct approval_run *run, const struct approval_request *request, const char *type, const char *more) {
    char detail[256];
    return !f_format(detail, sizeof(detail), "request=%s%s", request->id, more) && !wdr_event(&run->events, request->step, type, detail);
}

/* --- ask --- */

struct question { const char *step, *head, *gate, *message; int64_t timeout; char commit[80]; struct approval_binding binding; };

/* A gate that needs no answer about the commit passes without asking. */
static bool pass(struct approval_run *run, const struct question *question, const char *event) {
    char step[F_PATH], old[F_PATH], detail[96];
    if (!approval_step(run, question->step, step) || f_path(old, sizeof(old), step, "request-id") || f_format(detail, sizeof(detail), "commit=%s", question->commit)) return false;
    (void)unlink(old);
    return f_record_make(step, "attempt-1") && f_record_put(step, "attempts", "1") && f_record_put(step, "attempt-1/exit-code", "0") &&
        f_record_put_number(step, "attempt-1/completed-at", time(NULL)) && f_record_put(step, "authoritative-attempt", "1") && f_record_put(step, "state", "succeeded") &&
        !wdr_event(&run->events, question->step, event, detail);
}
static bool new_id(const struct approval_run *run, const struct question *question, const char *stage, char id[64]) {
    char step[F_PATH], previous[64], digest[65], *seed; struct hydra_text text = {0}; bool done;
    if (!approval_step(run, question->step, step)) return false;
    f_record_copy(step, "request-id", previous, sizeof(previous));
    hydra_text_format(&text, "step|%s|%s|%s|%s|%s|%lld|%ld", run->directory, question->step, question->binding.digest, previous, stage, (long long)time(NULL), (long)getpid());
    if (!(seed = hydra_text_take(&text))) return false;
    f_sha256_text(seed, strlen(seed), digest);
    done = !f_format(id, 64, "step_%.20s", digest);
    free(seed);
    return done;
}
static bool write_request(const struct question *question, const char *id, const char *stage) {
    char path[F_PATH]; int64_t now = time(NULL);
    return !f_path(path, sizeof(path), stage, "binding.tsv") && !f_write(path, question->binding.text, strlen(question->binding.text), true) &&
        f_record_put(stage, "request-id", id) && f_record_put(stage, "step-id", question->step) && f_record_put(stage, "head", question->head) &&
        f_record_put(stage, "name", question->gate) && f_record_put(stage, "message", question->message) && f_record_put(stage, "binding-hash", question->binding.digest) &&
        f_record_put(stage, "commit", question->commit) && f_record_put_number(stage, "created-at", now) &&
        f_record_put_number(stage, "expires-at", question->timeout ? now + question->timeout : 0) && f_record_put(stage, "state", "pending");
}
static bool publish(struct approval_run *run, const struct question *question) {
    char stage[F_PATH], place[F_PATH], step[F_PATH], id[64], detail[256];
    if (!f_record_make(run->directory, "approvals") || !approval_step(run, question->step, step) || f_format(stage, sizeof(stage), "%s/approvals/.request.XXXXXX", run->directory) ||
        !mkdtemp(stage)) return false;
    if (!new_id(run, question, stage, id) || !write_request(question, id, stage) || f_format(place, sizeof(place), "%s/approvals/%s", run->directory, id) || rename(stage, place)) {
        (void)f_remove_tree(stage);
        return false;
    }
    return f_record_put(step, "attempts", "1") && f_record_put(step, "request-id", id) && f_record_put(step, "state", "waiting-approval") &&
        !f_format(detail, sizeof(detail), "request=%s binding=%s", id, question->binding.digest) && !wdr_event(&run->events, question->step, "approval.requested", detail);
}
/* The workflow syntax cannot hold a plan's question; the plan can. No answer is
 * needed when a review approves this very commit, or when no protected path
 * changed. */
static bool plan_asks(struct approval_run *run, const struct question *question, const char *worktree) {
    char text[PLAN_QUESTION_LIMIT + 1]; struct question worded = *question; bool asks;
    if (!plan_question_ask(run->directory, question->step, question->commit, worktree, text, &asks)) return false;
    worded.message = text;
    return asks ? publish(run, &worded) : pass(run, question, text);
}
static bool ask(struct approval_run *run, struct question *question) {
    char worktree[F_PATH], *argv[] = {(char *)"git", (char *)"-C", worktree, (char *)"rev-parse", (char *)"HEAD", NULL}, *commit; struct report_head head; bool known;
    if (!approval_bind(run, question->step, question->head, question->gate, &question->binding) || !report_head_load(&head, question->head)) return false;
    /* Read after the binding: a commit made in between makes the binding stale,
     * so the commit shown is always the one an answer is about. */
    f_record_copy(head.head.directory, "worktree", worktree, sizeof(worktree));
    commit = f_answer_line(argv); known = commit && !f_copy(question->commit, sizeof(question->commit), commit);
    free(commit);
    if (!known) return false;
    return f_record_has(run->directory, "compiled.json") ? plan_asks(run, question, worktree) : publish(run, question);
}
static bool ask_step(struct approval_run *run, const struct graph_step *step) {
    struct question question = {.step = step->field[1], .head = step->field[GRAPH_HEAD], .gate = step->field[GRAPH_NAME], .message = step->field[GRAPH_MESSAGE],
        .timeout = strtoll(step->field[GRAPH_TIMEOUT], NULL, 10)};
    bool asked = ask(run, &question);
    free(question.binding.text);
    return asked;
}
bool approval_ask(struct approval_run *run, const char *step) {
    struct graph graph; const struct graph_step *found; bool asked = false;
    if (graph_load(&graph, run->directory) && (found = graph_find(&graph, step))) asked = ask_step(run, found);
    graph_free(&graph);
    return asked;
}

/* --- take up --- */

static bool take_answer(struct approval_run *run, const struct approval_request *request, const char *step) {
    bool approved = !strcmp(request->answer, "approve"); char type[32];
    if ((!approved && strcmp(request->answer, "reject")) || !f_record_is(request->directory, "decision/binding-hash", request->digest)) return false;
    return f_record_make(step, "attempt-1") && f_record_put(step, "attempt-1/exit-code", approved ? "0" : "1") && f_record_put_number(step, "attempt-1/completed-at", time(NULL)) &&
        f_record_put(step, "authoritative-attempt", "1") && f_record_put(step, "state", approved ? "succeeded" : "failed") && f_record_put(request->directory, "state", request->answer) &&
        !f_format(type, sizeof(type), "approval.%s", request->answer) && approval_event(run, request, type, "");
}
static bool ask_again(struct approval_run *run, const struct graph_step *step, const struct approval_request *request, bool changed) {
    return f_record_put(request->directory, "state", changed ? "stale" : "expired") && approval_event(run, request, changed ? "approval.stale" : "approval.expired", "") &&
        ask_step(run, step);
}
static bool take_up(struct approval_run *run, const struct graph_step *step, const char *directory) {
    struct approval_request request; char id[64]; bool same;
    f_record_copy(directory, "request-id", id, sizeof(id));
    if (!approval_load(run, id, &request) || !approval_same(run, &request, &same)) return false;
    if (!same || approval_over(&request)) return ask_again(run, step, &request, !same);
    return !f_record_has(request.directory, "decision") || take_answer(run, &request, directory);
}
static bool take_up_locked(struct approval_run *run, const struct graph_step *step) {
    char directory[F_PATH], lock[256]; bool done;
    if (strcmp(step->field[GRAPH_KIND], "approval-wait")) return true;
    if (!approval_step(run, step->field[1], directory) || !approval_lock_name(run, step->field[1], lock)) return false;
    /* When the lock is held someone answers right now; the answer wakes the run. */
    if (!f_record_is(directory, "state", "waiting-approval") || !f_lock(lock, "workflow approval")) return true;
    done = take_up(run, step, directory);
    f_unlock(lock);
    return done;
}
bool approval_take_up(struct approval_run *run) {
    struct graph graph; bool done = graph_load(&graph, run->directory);
    for (size_t i = 0; done && i < graph.count; i++) done = take_up_locked(run, &graph.steps[i]);
    graph_free(&graph);
    return done;
}

/* --- guard --- */

static bool holds(struct approval_run *run, const char *question, const char *step) {
    char directory[F_PATH], id[64]; struct approval_request request; bool same;
    if (!approval_step(run, question, directory)) return false;
    if (!f_record_has(directory, "request-id")) return true;
    f_record_copy(directory, "request-id", id, sizeof(id));
    if (!approval_load(run, id, &request) || strcmp(request.answer, "approve")) return false;
    if (f_record_has(request.directory, "released")) return true;
    if (!approval_same(run, &request, &same) || !same || !f_record_is(request.directory, "decision/binding-hash", request.digest) || approval_over(&request)) return false;
    return !f_record_has(run->directory, "compiled.json") || f_record_put(request.directory, "released", step);
}
bool approval_guard(struct approval_run *run, const char *step) {
    struct graph graph; const struct graph_step *found; char *needs = NULL, *rest = NULL; bool done;
    if (graph_load(&graph, run->directory) && (found = graph_find(&graph, step))) needs = strdup(found->field[GRAPH_NEEDS]);
    done = needs != NULL;
    for (char *id = done ? strtok_r(needs, ",", &rest) : NULL; done && id; id = strtok_r(NULL, ",", &rest)) done = !strcmp(id, "-") || holds(run, id, step);
    free(needs); graph_free(&graph);
    return done;
}
