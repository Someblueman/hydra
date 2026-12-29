#include "fleet/agent/agent.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_push.h"
#include "fleet/review_contract.h"
#include "fleet/task/task.h"
#include "fleet/review_result_internal.h"
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

size_t rr_length(json_object *array)
{
    return json_object_is_type(array, json_type_array) ? json_object_array_length(array) : 0U;
}

/* Read at most limit bytes of a regular, non-linked file. Non-text bytes are
 * replaced so that excerpts can be shown in a terminal. */
char *review_bounded_text(const char *path, size_t limit, size_t *total)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    struct stat st;
    char *text;
    ssize_t n;
    if (fd < 0)
        return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !(text = malloc(limit + 1U))) {
        close(fd);
        return NULL;
    }
    n = read(fd, text, limit);
    close(fd);
    if (n < 0) {
        free(text);
        return NULL;
    }
    for (ssize_t i = 0; i < n; i++)
        if (((unsigned char)text[i] < 32U && text[i] != '\n' && text[i] != '\t') || text[i] == 127)
            text[i] = '?';
    text[n] = 0;
    if (total)
        *total = (size_t)st.st_size;
    return text;
}

bool review_epoch_at(const char *directory, const char *name, long long *out)
{
    char *text = review_scalar(directory, name), *end = NULL;
    bool ok = text && *text && strspn(text, "0123456789") == strlen(text);
    if (ok)
        *out = strtoll(text, &end, 10);
    free(text);
    return ok && *out > 0;
}

/* The exec run that a workflow attempt delegated to, from its recorded
 * output: a JSON exec envelope or the human "Exec run run_ID" heading. */
static bool exec_run_id(const char *attempt, char run[64])
{
    char path[F_PATH], *text, *at;
    size_t n;
    bool ok = false;
    if (f_path(path, sizeof(path), attempt, "stdout") || !(text = review_bounded_text(path, RR_TEXT, NULL)))
        return false;
    at = strstr(text, "\"run_id\":\"run_");
    at = at ? at + 10 : strstr(text, "Exec run run_");
    if (at && !strncmp(at, "Exec run ", 9))
        at += 9;
    if (at) {
        n = strspn(at + 4, "0123456789abcdef") + 4U;
        ok = n > 4U && n < 64U && snprintf(run, 64, "%.*s", (int)n, at) < 64;
    }
    free(text);
    return ok;
}

static bool exec_head_dir(const char *project, const char *run, char out[F_PATH])
{
    char base[F_PATH];
    DIR *dir;
    struct dirent *entry;
    bool found = false;
    if (snprintf(base, sizeof(base), "%s/exec/%s", project, run) >= (int)sizeof(base) || !(dir = opendir(base)))
        return false;
    while ((entry = readdir(dir))) {
        if (strncmp(entry->d_name, "head_", 5) || !f_name(entry->d_name))
            continue;
        if (found || f_path(out, F_PATH, base, entry->d_name)) {
            found = false;
            break;
        }
        found = true;
    }
    closedir(dir);
    return found;
}

static void copy_count(json_object *out, const char *key, json_object *usage, const char *field)
{
    json_object *value = f_field(usage, field);
    json_object_object_add(out, key,
                           json_object_is_type(value, json_type_int) && json_object_get_int64(value) >= 0
                               ? json_object_new_int64(json_object_get_int64(value))
                               : NULL);
}

void review_copy_text_field(json_object *out, const char *key, const char *value)
{
    json_object_object_add(out, key, value && *value ? json_object_new_string(value) : NULL);
}

json_object *review_attempt_agent(const char *project, const char *attempt, char exec_log[F_PATH])
{
    char run[64], head[F_PATH], path[F_PATH];
    json_object *record, *out, *usage, *cost;
    exec_log[0] = 0;
    if (!exec_run_id(attempt, run) || !exec_head_dir(project, run, head))
        return NULL;
    if (!f_path(path, sizeof(path), head, "stdout"))
        (void)f_copy(exec_log, F_PATH, path);
    if (f_path(path, sizeof(path), head, "agent.json") || !(record = f_read_json(path, F_LIMIT)))
        return NULL;
    out = json_object_new_object();
    usage = f_field(record, "usage");
    review_copy_text_field(out, "profile", f_string(record, "profile"));
    review_copy_text_field(out, "executable_version", f_string(f_field(record, "probe"), "executable_version"));
    review_copy_text_field(out, "model", agent_receipt_setting(record, "model"));
    review_copy_text_field(out, "effort", agent_receipt_setting(record, "reasoning_effort"));
    review_copy_text_field(out, "state", f_string(record, "state"));
    copy_count(out, "tokens_in", usage, "input_tokens");
    copy_count(out, "tokens_cached", usage, "cached_input_tokens");
    copy_count(out, "tokens_out", usage, "output_tokens");
    cost = f_field(usage, "cost_usd");
    json_object_object_add(out, "cost_usd",
                           (json_object_is_type(cost, json_type_double) || json_object_is_type(cost, json_type_int)) &&
                                   isfinite(json_object_get_double(cost)) && json_object_get_double(cost) >= 0
                               ? json_object_new_double(json_object_get_double(cost))
                               : NULL);
    json_object_put(record);
    return out;
}

bool review_attempt_dir(const struct rr *r, const char *step, char out[F_PATH])
{
    return step && !plan_attempt_directory(r->run, step, out);
}

static void step_timing(json_object *row, const char *run, const char *id, const char *attempt)
{
    char directory[F_PATH];
    long long started, completed;
    if (snprintf(directory, sizeof(directory), "%s/steps/%s", run, id) >= (int)sizeof(directory))
        return;
    {
        char *state = review_scalar(directory, "state"), *attempts = review_scalar(directory, "attempts");
        review_copy_text_field(row, "state", state);
        review_copy_text_field(row, "attempts", attempts);
        free(state);
        free(attempts);
    }
    if (attempt && review_epoch_at(directory, "started-at", &started) && review_epoch_at(attempt, "completed-at", &completed) &&
        completed >= started) {
        f_int_add(row, "seconds", completed - started);
        f_int_add(row, "completed_at", completed);
    }
}

static bool attempt_has(const char *attempt, const char *name)
{
    char path[F_PATH];
    return !f_path(path, sizeof(path), attempt, name) && !access(path, F_OK);
}
/* Why Hydra itself stopped a step: a merge that failed, a check it did not
 * run because tracked files had changed, or an agent step that changed
 * nothing, or a plan that failed on another computer. A command's own output
 * is not one. */
static void step_reason(json_object *row, json_object *step, const char *attempt)
{
    char path[F_PATH];
    size_t total = 0;
    char *text;
    if (strcmp(f_string(row, "state") ? f_string(row, "state") : "", "failed"))
        return;
    if (!f_field(f_field(step, "args"), "merge") && !plan_away_step(step) &&
        !attempt_has(attempt, "head-changes") && !attempt_has(attempt, "no-changes"))
        return;
    if (f_path(path, sizeof(path), attempt, "stderr") || !(text = review_bounded_text(path, RR_TEXT, &total)))
        return;
    if (*text)
        f_string_add(row, "reason", text);
    free(text);
}

/* What the user answered to a human step, who and about which commit. */
static void step_answer(json_object *row, const struct rr *r, json_object *step)
{
    char directory[F_PATH], decision[F_PATH], *request, *commit, *action, *actor;
    review_copy_text_field(row, "question", f_string(f_field(step, "args"), "question"));
    if (snprintf(directory, sizeof(directory), "%s/steps/%s", r->run, f_string(step, "id")) >= (int)sizeof(directory) ||
        !(request = review_scalar(directory, "request-id")))
        return;
    if (f_name(request) && snprintf(directory, sizeof(directory), "%s/approvals/%s", r->run, request) < (int)sizeof(directory)) {
        char *message = review_scalar(directory, "message");
        review_copy_text_field(row, "question", message);
        free(message);
        commit = review_scalar(directory, "commit");
        review_copy_text_field(row, "commit", commit);
        free(commit);
        if (!f_path(decision, sizeof(decision), directory, "decision") && (action = review_scalar(decision, "action"))) {
            actor = review_scalar(decision, "actor-label");
            f_string_add(row, "decision", action);
            review_copy_text_field(row, "decided_by", actor && *actor ? actor : NULL);
            free(actor);
            free(action);
        }
    }
    free(request);
}

static json_object *step_row(const struct rr *r, json_object *step)
{
    const char *id = f_string(step, "id");
    json_object *row = json_object_new_object(), *args = f_field(step, "args"), *agent;
    char attempt[F_PATH], log[F_PATH];
    bool has_attempt = review_attempt_dir(r, id, attempt);
    review_copy_text_field(row, "id", id);
    review_copy_text_field(row, "kind", f_string(step, "kind"));
    review_copy_text_field(row, "role", f_string(step, "role"));
    review_copy_text_field(row, "head", f_string(args, "head") ? f_string(args, "head") : f_string(args, "branch"));
    step_timing(row, r->run, id, has_attempt ? attempt : NULL);
    if (has_attempt && f_string(args, "profile") && (agent = review_attempt_agent(r->project, attempt, log)))
        json_object_object_add(row, "agent", agent);
    if (has_attempt) {
        char *skipped = review_scalar(attempt, "skipped");
        step_reason(row, step, attempt);
        review_copy_text_field(row, "skipped", skipped);
        free(skipped);
    }
    if (plan_human(step))
        step_answer(row, r, step);
    if (plan_review_step(step))
        json_object_object_add(row, "review", plan_review_read(r->run, id));
    if (plan_checks_step(step))
        json_object_object_add(row, "github_checks", plan_review_read(r->run, id));
    if (plan_push_step(step))
        json_object_object_add(row, "pushed", plan_push_read(r->run, id));
    return row;
}

static json_object *review_steps(const struct rr *r)
{
    json_object *rows = json_object_new_array(), *steps = f_field(r->plan, "steps");
    for (size_t i = 0; i < rr_length(steps); i++)
        json_object_array_add(rows, step_row(r, json_object_array_get_idx(steps, i)));
    return rows;
}

static char *shell_word(const char *text)
{
    size_t n = strlen(text), used = 1;
    char *out = malloc(n * 4U + 3U);
    if (!out)
        return NULL;
    out[0] = '\'';
    for (size_t i = 0; i < n; i++) {
        if (text[i] == '\'') {
            memcpy(out + used, "'\\''", 4);
            used += 4;
        } else
            out[used++] = text[i];
    }
    out[used++] = '\'';
    out[used] = 0;
    return out;
}

/* Work in the worker's worktree that its branch lacks is kept by committing it
 * there; landing the branch then carries it. */
static void review_keep(const struct rr *r, json_object *out, json_object *changes)
{
    json_object *uncommitted = f_field(changes, "uncommitted_changes");
    const char *worktree = f_string(changes, "worktree");
    char line[F_PATH * 2], subject[160], *where, *message;
    if (!uncommitted)
        return;
    json_object_object_add(out, "landable", json_object_new_boolean(!json_object_get_boolean(uncommitted)));
    if (!json_object_get_boolean(uncommitted) || !worktree)
        return;
    (void)snprintf(subject, sizeof(subject), "Result of plan %s", f_string(r->plan, "id") ? f_string(r->plan, "id") : "run");
    where = shell_word(worktree);
    message = shell_word(subject);
    if (where && message &&
        snprintf(line, sizeof(line), "cd %s && git add -A && git commit -m %s", where, message) < (int)sizeof(line))
        f_string_add(out, "keep", line);
    free(where);
    free(message);
}

/* Where hydra land merged this run's result: "commit<TAB>branch<TAB>merge". */
static void review_landed(const struct rr *r, json_object *out)
{
    char *text = review_scalar(r->run, "landed"), *fields[3], *cursor = text;
    size_t i;
    for (i = 0; i < 3 && cursor; i++) {
        fields[i] = cursor;
        cursor = strchr(cursor, '\t');
        if (cursor)
            *cursor++ = 0;
    }
    if (i == 3 && (task_hex(fields[2], 40) || task_hex(fields[2], 64))) {
        json_object *landed = json_object_new_object();
        f_string_add(landed, "commit", fields[0]);
        f_string_add(landed, "into", fields[1]);
        f_string_add(landed, "merge", fields[2]);
        json_object_object_add(out, "landed", landed);
    }
    free(text);
}

/* The one way to land a result is hydra land, which merges only the verified
 * commit into the checkout's current branch after confirmation, never pushes,
 * and then removes the worker head, and the heads the plan merged into it, but
 * keeps their branches. Removing the plan's
 * other heads with --protect-untracked refuses while a worktree still holds
 * uncommitted or untracked work, so a cleanup cannot discard it. */
static bool merged_head(const struct rr *r, const char *head)
{
    json_object *steps = f_field(r->plan, "steps");
    for (size_t i = 0; i < rr_length(steps); i++) {
        json_object *merge = f_field(f_field(json_object_array_get_idx(steps, i), "args"), "merge");
        for (size_t j = 0; j < rr_length(merge); j++) {
            json_object *source = plan_find(steps, f_text(json_object_array_get_idx(merge, j)));
            const char *from = f_string(f_field(source, "args"), "head");
            if (from && !strcmp(from, head))
                return true;
        }
    }
    return false;
}

static json_object *review_next(const struct rr *r, json_object *steps, json_object *changes)
{
    json_object *out = json_object_new_object(), *cleanup = json_object_new_array();
    const char *branch = review_changes_branch(r);
    char line[F_PATH * 2];
    if (branch && plan_id(branch) && snprintf(line, sizeof(line), "hydra land %s", branch) < (int)sizeof(line))
        f_string_add(out, "land", line);
    review_keep(r, out, changes);
    review_landed(r, out);
    for (size_t i = 0; i < rr_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        const char *kind = f_string(step, "kind"), *head = f_string(step, "head");
        if (!kind || !head || strcmp(kind, "spawn") || !plan_id(head) || (branch && !strcmp(head, branch)))
            continue;
        if (r->delivery && merged_head(r, head)) {
            json_object_object_add(out, "lands_merged_heads", json_object_new_boolean(true));
            continue;
        }
        if (snprintf(line, sizeof(line), "hydra kill %s --protect-untracked", head) < (int)sizeof(line))
            json_object_array_add(cleanup, json_object_new_string(line));
    }
    json_object_object_add(out, "cleanup", cleanup);
    return out;
}

static const char *review_verdict(const struct rr *r, const char *state)
{
    if (r->delivery)
        return "pass";
    if (!state)
        return "unknown";
    if (!strcmp(state, "succeeded"))
        return "not_verified";
    if (!strcmp(state, "failed") || !strcmp(state, "cancelled"))
        return "fail";
    return "pending";
}

json_object *review_result(const char *run, const char *project, json_object *delivery)
{
    char path[F_PATH];
    json_object *compiled, *out, *steps, *changes;
    struct rr r = {run, project, NULL, delivery, ""};
    char *state, *repo;
    if (f_path(path, sizeof(path), run, "compiled.json") || !(compiled = plan_read(path)))
        return NULL;
    r.plan = f_field(compiled, "plan");
    repo = review_scalar(project, "repo-root");
    if (repo)
        (void)f_copy(r.repo, sizeof(r.repo), repo);
    free(repo);
    out = json_object_new_object();
    state = review_scalar(run, "state");
    review_copy_text_field(out, "workflow", f_string(r.plan, "id"));
    review_copy_text_field(out, "objective", f_string(r.plan, "objective"));
    review_copy_text_field(out, "run_state", state);
    f_string_add(out, "verdict", review_verdict(&r, state));
    json_object_object_add(out, "deliverables", review_deliverables(&r));
    json_object_object_add(out, "requirements", review_requirements(&r));
    json_object_object_add(out, "checks", review_checks_detail(&r));
    steps = review_steps(&r);
    json_object_object_add(out, "steps", steps);
    changes = review_changes(&r);
    json_object_object_add(out, "changes", changes);
    json_object_object_add(out, "next", review_next(&r, steps, changes));
    free(state);
    json_object_put(compiled);
    return out;
}
