#include "fleet/review_result.h"
#include "fleet/agent/agent.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_push.h"
#include "fleet/review_contract.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/task/task.h"
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Every excerpt is bounded independently; the framed review caps the total. */
#define RR_TEXT 4096U
#define RR_LOG (256U * 1024U)
#define RR_DIFF (96U * 1024U)
#define RR_DIFF_LINES 1500U
#define RR_COMMITS 50U
#define RR_FILES 200U
#define RR_SUMMARY 12U

struct rr {
    const char *run, *project;
    json_object *plan, *delivery;
    char repo[F_PATH];
};

size_t rr_length(json_object *array)
{
    return json_object_is_type(array, json_type_array) ? json_object_array_length(array) : 0U;
}

/* Read at most limit bytes of a regular, non-linked file. Non-text bytes are
 * replaced so that excerpts can be shown in a terminal. */
static char *bounded_text(const char *path, size_t limit, size_t *total)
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

static bool epoch_at(const char *directory, const char *name, long long *out)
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
    if (f_path(path, sizeof(path), attempt, "stdout") || !(text = bounded_text(path, RR_TEXT, NULL)))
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

static void copy_text_field(json_object *out, const char *key, const char *value)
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
    copy_text_field(out, "profile", f_string(record, "profile"));
    copy_text_field(out, "executable_version", f_string(f_field(record, "probe"), "executable_version"));
    copy_text_field(out, "model", agent_receipt_setting(record, "model"));
    copy_text_field(out, "effort", agent_receipt_setting(record, "reasoning_effort"));
    copy_text_field(out, "state", f_string(record, "state"));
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

static bool attempt_dir(const struct rr *r, const char *step, char out[F_PATH])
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
        copy_text_field(row, "state", state);
        copy_text_field(row, "attempts", attempts);
        free(state);
        free(attempts);
    }
    if (attempt && epoch_at(directory, "started-at", &started) && epoch_at(attempt, "completed-at", &completed) &&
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
    if (f_path(path, sizeof(path), attempt, "stderr") || !(text = bounded_text(path, RR_TEXT, &total)))
        return;
    if (*text)
        f_string_add(row, "reason", text);
    free(text);
}

/* What the user answered to a human step, who and about which commit. */
static void step_answer(json_object *row, const struct rr *r, json_object *step)
{
    char directory[F_PATH], decision[F_PATH], *request, *commit, *action, *actor;
    copy_text_field(row, "question", f_string(f_field(step, "args"), "question"));
    if (snprintf(directory, sizeof(directory), "%s/steps/%s", r->run, f_string(step, "id")) >= (int)sizeof(directory) ||
        !(request = review_scalar(directory, "request-id")))
        return;
    if (f_name(request) && snprintf(directory, sizeof(directory), "%s/approvals/%s", r->run, request) < (int)sizeof(directory)) {
        char *message = review_scalar(directory, "message");
        copy_text_field(row, "question", message);
        free(message);
        commit = review_scalar(directory, "commit");
        copy_text_field(row, "commit", commit);
        free(commit);
        if (!f_path(decision, sizeof(decision), directory, "decision") && (action = review_scalar(decision, "action"))) {
            actor = review_scalar(decision, "actor-label");
            f_string_add(row, "decision", action);
            copy_text_field(row, "decided_by", actor && *actor ? actor : NULL);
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
    bool has_attempt = attempt_dir(r, id, attempt);
    copy_text_field(row, "id", id);
    copy_text_field(row, "kind", f_string(step, "kind"));
    copy_text_field(row, "role", f_string(step, "role"));
    copy_text_field(row, "head", f_string(args, "head") ? f_string(args, "head") : f_string(args, "branch"));
    step_timing(row, r->run, id, has_attempt ? attempt : NULL);
    if (has_attempt && f_string(args, "profile") && (agent = review_attempt_agent(r->project, attempt, log)))
        json_object_object_add(row, "agent", agent);
    if (has_attempt) {
        char *skipped = review_scalar(attempt, "skipped");
        step_reason(row, step, attempt);
        copy_text_field(row, "skipped", skipped);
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

static json_object *deliverable_row(const struct rr *r, json_object *d)
{
    json_object *row = json_object_new_object(), *sealed = f_field(f_field(r->delivery, "deliverables"), f_string(d, "id"));
    char attempt[F_PATH], path[F_PATH];
    size_t total = 0;
    char *text = NULL;
    copy_text_field(row, "id", f_string(d, "id"));
    copy_text_field(row, "description", f_string(d, "description"));
    copy_text_field(row, "step", f_string(d, "step"));
    copy_text_field(row, "output", f_string(d, "output"));
    if (attempt_dir(r, f_string(d, "step"), attempt) && plan_id(f_string(d, "output")) &&
        snprintf(path, sizeof(path), "%s/artifacts/%s", attempt, f_string(d, "output")) < (int)sizeof(path))
        text = bounded_text(path, RR_TEXT, &total);
    f_string_add(row, "state", sealed ? "verified" : text ? "recorded_unverified" : "unavailable");
    if (text) {
        f_string_add(row, "text", text);
        f_int_add(row, "bytes", (long long)total);
        json_object_object_add(row, "truncated", json_object_new_boolean(total > RR_TEXT));
    }
    free(text);
    return row;
}

static json_object *review_deliverables(const struct rr *r)
{
    json_object *rows = json_object_new_array(), *items = f_field(r->plan, "deliverables");
    for (size_t i = 0; i < rr_length(items); i++)
        json_object_array_add(rows, deliverable_row(r, json_object_array_get_idx(items, i)));
    return rows;
}

/* An unverified report is read only to explain a failure or pending state;
 * it never contributes a pass. */
static json_object *check_report(const struct rr *r, json_object *check, bool *verified)
{
    json_object *report = f_field(f_field(r->delivery, "checks"), f_string(check, "id"));
    char attempt[F_PATH], path[F_PATH];
    *verified = report != NULL;
    if (report)
        return json_object_get(report);
    if (!attempt_dir(r, f_string(check, "step"), attempt) || !plan_id(f_string(check, "report")) ||
        snprintf(path, sizeof(path), "%s/artifacts/%s", attempt, f_string(check, "report")) >= (int)sizeof(path))
        return NULL;
    return f_read_json(path, 64U * 1024U);
}

/* A check step that failed without sealing its report has still decided:
 * its requirement failed, and nothing about it is pending. */
static bool check_step_failed(const struct rr *r, json_object *check)
{
    char directory[F_PATH], *state;
    bool failed;
    if (!check || !plan_id(f_string(check, "step")) ||
        snprintf(directory, sizeof(directory), "%s/steps/%s", r->run, f_string(check, "step")) >= (int)sizeof(directory))
        return false;
    state = review_scalar(directory, "state");
    failed = state && !strcmp(state, "failed");
    free(state);
    return failed;
}

static const char *requirement_state(const struct rr *r, json_object *requirement)
{
    json_object *check = plan_find(f_field(r->plan, "checks"), f_string(requirement, "check")), *report;
    const char *state = "not_reported";
    bool verified = false;
    report = check ? check_report(r, check, &verified) : NULL;
    if (!report)
        return check_step_failed(r, check) ? "fail" : r->delivery ? "not_reported" : "pending";
    if (verified)
        state = f_json_listed(f_field(report, "requirements"), f_string(requirement, "id")) ? "pass" : "not_reported";
    else if (f_string(report, "verdict") && !strcmp(f_string(report, "verdict"), "fail"))
        state = "fail";
    else
        state = "unverified";
    json_object_put(report);
    return state;
}

static json_object *review_requirements(const struct rr *r)
{
    json_object *rows = json_object_new_array(), *items = f_field(r->plan, "requirements");
    for (size_t i = 0; i < rr_length(items); i++) {
        json_object *item = json_object_array_get_idx(items, i), *row = json_object_new_object();
        copy_text_field(row, "id", f_string(item, "id"));
        copy_text_field(row, "criterion", f_string(item, "criterion"));
        copy_text_field(row, "check", f_string(item, "check"));
        f_string_add(row, "state", requirement_state(r, item));
        json_object_array_add(rows, row);
    }
    return rows;
}

static bool summary_line(const char *line)
{
    static const char *const words[] = {"passed", "failed", "total", "tests", "summary", "error", "not ok",
                                        "# pass", "# fail", "ran ", "skipped", "fail:", "pass:"};
    char lower[256];
    size_t n = strlen(line), i;
    if (!n || n >= sizeof(lower))
        return false;
    for (i = 0; i <= n; i++)
        lower[i] = (char)(line[i] >= 'A' && line[i] <= 'Z' ? line[i] + 32 : line[i]);
    if (strstr(lower, "[pass]") || !strncmp(lower, "ok ", 3))
        return false;
    for (i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        if (strstr(lower, words[i]))
            return true;
    return strstr(lower, "[fail]") != NULL;
}

static void count_marker(json_object *counts, const char *line)
{
    const char *key = strstr(line, "[PASS]") ? "pass" : strstr(line, "[FAIL]") ? "fail"
                      : !strncmp(line, "not ok ", 7)                        ? "not_ok"
                      : !strncmp(line, "ok ", 3)                            ? "ok"
                                                                            : NULL;
    if (key)
        f_int_add(counts, key, json_object_get_int64(f_field(counts, key)) + 1);
}

/* A bounded, filtered view of a check's output: marker counts plus lines that
 * look like test summaries or failures. The complete log stays referenced. */
static json_object *log_summary(const char *text)
{
    json_object *out = json_object_new_object(), *counts = json_object_new_object(), *lines = json_object_new_array();
    const char *line = text;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        char copy[256];
        if (n < sizeof(copy)) {
            memcpy(copy, line, n);
            copy[n] = 0;
            count_marker(counts, copy);
            if (summary_line(copy) && rr_length(lines) < RR_SUMMARY)
                json_object_array_add(lines, json_object_new_string(copy));
        }
        line = end ? end + 1 : NULL;
    }
    json_object_object_add(out, "counts", counts);
    json_object_object_add(out, "lines", lines);
    return out;
}

static void check_command(json_object *row, json_object *step, const char *attempt)
{
    json_object *args = f_field(step, "args"), *argv = f_field(args, "argv");
    char *exit_code = attempt ? review_scalar(attempt, "exit-code") : NULL;
    copy_text_field(row, "head", f_string(args, "head"));
    if (json_object_is_type(argv, json_type_array))
        json_object_object_add(row, "argv", json_object_get(argv));
    copy_text_field(row, "exit_code", exit_code);
    free(exit_code);
}

static void check_log(json_object *row, const struct rr *r, const char *attempt)
{
    char log[F_PATH], path[F_PATH];
    size_t total = 0;
    char *text;
    json_object *agent = review_attempt_agent(r->project, attempt, log);
    json_object_put(agent);
    if (!log[0] && !f_path(path, sizeof(path), attempt, "stdout"))
        (void)f_copy(log, sizeof(log), path);
    if (!log[0] || !(text = bounded_text(log, RR_LOG, &total)))
        return;
    f_string_add(row, "log", log);
    f_int_add(row, "log_bytes", (long long)total);
    json_object_object_add(row, "summary", log_summary(text));
    free(text);
}

static json_object *check_row(const struct rr *r, json_object *check)
{
    json_object *row = json_object_new_object(), *step = plan_find(f_field(r->plan, "steps"), f_string(check, "step")), *report;
    char attempt[F_PATH];
    bool verified = false, has_attempt = attempt_dir(r, f_string(check, "step"), attempt);
    copy_text_field(row, "id", f_string(check, "id"));
    copy_text_field(row, "method", f_string(check, "method"));
    copy_text_field(row, "definition", f_string(check, "definition"));
    copy_text_field(row, "step", f_string(check, "step"));
    check_command(row, step, has_attempt ? attempt : NULL);
    report = check_report(r, check, &verified);
    copy_text_field(row, "verdict", f_string(report, "verdict"));
    copy_text_field(row, "evidence", f_string(report, "evidence"));
    json_object_object_add(row, "verified", json_object_new_boolean(verified));
    json_object_put(report);
    if (has_attempt)
        check_log(row, r, attempt);
    return row;
}

static json_object *review_checks_detail(const struct rr *r)
{
    json_object *rows = json_object_new_array(), *items = f_field(r->plan, "checks");
    for (size_t i = 0; i < rr_length(items); i++)
        json_object_array_add(rows, check_row(r, json_object_array_get_idx(items, i)));
    return rows;
}

static char *git_text(const char *repo, char *const args[], size_t limit)
{
    char *argv[16];
    size_t n = 0;
    struct f_capture capture = {0};
    char *text = NULL;
    argv[n++] = "git";
    argv[n++] = "-C";
    argv[n++] = (char *)repo;
    argv[n++] = "-c";
    argv[n++] = "core.quotepath=off";
    while (*args && n < 15)
        argv[n++] = *args++;
    argv[n] = NULL;
    if (review_git_hermetic() && !f_run(argv, NULL, 0, 30, &capture) && !capture.status && capture.out) {
        if (capture.out_bytes > limit)
            capture.out[limit] = 0;
        text = capture.out;
        capture.out = NULL;
    }
    f_capture_free(&capture);
    return text;
}

/* Heads are matched by their recorded branch; the base is the commit the head
 * was created from. Both come from state v2, never from the caller. */
static bool head_for_branch(const char *project, const char *branch, char head[F_PATH])
{
    char heads[F_PATH];
    DIR *dir;
    struct dirent *entry;
    bool found = false;
    if (!branch || f_path(heads, sizeof(heads), project, "heads") || !(dir = opendir(heads)))
        return false;
    while (!found && (entry = readdir(dir))) {
        char *value;
        if (strncmp(entry->d_name, "head_", 5) || f_path(head, F_PATH, heads, entry->d_name))
            continue;
        value = review_scalar(head, "branch");
        found = value && !strcmp(value, branch);
        free(value);
    }
    closedir(dir);
    return found;
}

/* Split one "commit<TAB>time<TAB>author<TAB>subject" log line in place. */
static bool commit_fields(char *line, char *fields[4])
{
    char *cursor = line;
    size_t i;
    for (i = 0; i < 4 && cursor; i++) {
        fields[i] = cursor;
        cursor = i < 3 ? strchr(cursor, '\t') : NULL;
        if (cursor)
            *cursor++ = 0;
    }
    return i == 4;
}

static json_object *commit_rows(const char *repo, const char *range, long long finished)
{
    char *args[] = {"log", "--no-color", "--format=%h%x09%ct%x09%an%x09%s", "-n", "51", (char *)range, NULL};
    char *text = git_text(repo, args, 64U * 1024U), *line, *save = NULL;
    json_object *rows = json_object_new_array();
    for (line = text ? strtok_r(text, "\n", &save) : NULL; line && rr_length(rows) < RR_COMMITS;
         line = strtok_r(NULL, "\n", &save)) {
        char *fields[4];
        json_object *row;
        if (!commit_fields(line, fields))
            continue;
        row = json_object_new_object();
        f_string_add(row, "commit", fields[0]);
        f_string_add(row, "author", fields[2]);
        f_string_add(row, "subject", fields[3]);
        f_int_add(row, "time", strtoll(fields[1], NULL, 10));
        json_object_object_add(row, "after_step",
                               json_object_new_boolean(finished > 0 && strtoll(fields[1], NULL, 10) > finished));
        json_object_array_add(rows, row);
    }
    free(text);
    return rows;
}

static json_object *file_rows(const char *repo, const char *range)
{
    char *args[] = {"diff", "--no-color", "--no-ext-diff", "--numstat", (char *)range, NULL};
    char *text = git_text(repo, args, 64U * 1024U), *line, *save = NULL;
    json_object *rows = json_object_new_array();
    for (line = text ? strtok_r(text, "\n", &save) : NULL; line && rr_length(rows) < RR_FILES;
         line = strtok_r(NULL, "\n", &save)) {
        char *first = strchr(line, '\t'), *second = first ? strchr(first + 1, '\t') : NULL;
        json_object *row;
        if (!second)
            continue;
        *first = 0;
        *second = 0;
        row = json_object_new_object();
        f_string_add(row, "path", second + 1);
        f_string_add(row, "added", line);
        f_string_add(row, "deleted", first + 1);
        json_object_array_add(rows, row);
    }
    free(text);
    return rows;
}

/* The rows above are bounded; these totals cover the whole range. */
static void change_totals(json_object *out, const char *repo, const char *range)
{
    char *count_args[] = {"rev-list", "--count", (char *)range, NULL};
    char *stat_args[] = {"diff", "--no-ext-diff", "--shortstat", (char *)range, NULL};
    char *commits = git_text(repo, count_args, 64), *stat = git_text(repo, stat_args, 256), *part, *save = NULL;
    long long files = 0, added = 0, deleted = 0;
    for (part = stat ? strtok_r(stat, ",", &save) : NULL; part; part = strtok_r(NULL, ",", &save)) {
        long long value = strtoll(part, NULL, 10);
        if (strstr(part, " file")) files = value;
        else if (strstr(part, " insertion")) added = value;
        else if (strstr(part, " deletion")) deleted = value;
    }
    if (commits) f_int_add(out, "commit_count", strtoll(commits, NULL, 10));
    if (stat) {
        f_int_add(out, "file_count", files);
        f_int_add(out, "lines_added", added);
        f_int_add(out, "lines_deleted", deleted);
    }
    free(commits);
    free(stat);
}

static void diff_text(json_object *out, const char *repo, const char *range)
{
    char *args[] = {"diff", "--no-color", "--no-ext-diff", (char *)range, NULL};
    char *text = git_text(repo, args, RR_DIFF + 1U), *cursor = text;
    size_t lines = 0;
    bool truncated = text && strlen(text) > RR_DIFF;
    if (!text)
        return;
    while (cursor && (cursor = strchr(cursor, '\n')) && ++lines < RR_DIFF_LINES)
        cursor++;
    if (cursor && lines >= RR_DIFF_LINES) {
        cursor[1] = 0;
        truncated = true;
    }
    if (strlen(text) > RR_DIFF)
        text[RR_DIFF] = 0;
    f_string_add(out, "diff", text);
    json_object_object_add(out, "diff_truncated", json_object_new_boolean(truncated));
    free(text);
}

#define REVIEW_UNCOMMITTED_PATHS 10

/* Uncommitted changes and untracked files in the worker's worktree are not on
 * its branch, so landing the branch would leave them behind. The first
 * porcelain lines name them; the count covers all of them. */
static void uncommitted_paths(json_object *out, const char *worktree, char *text)
{
    json_object *paths = json_object_new_array();
    int count = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        if (count++ < REVIEW_UNCOMMITTED_PATHS)
            json_object_array_add(paths, json_object_new_string(line));
    }
    f_string_add(out, "worktree", worktree);
    json_object_object_add(out, "uncommitted_paths", paths);
    json_object_object_add(out, "uncommitted_count", json_object_new_int(count));
}

static void worktree_state(json_object *out, const char *head)
{
    char *worktree = review_scalar(head, "worktree"), *text = NULL;
    char *args[] = {"status", "--porcelain", "--untracked-files=normal", NULL};
    struct stat st;
    if (worktree && !lstat(worktree, &st) && S_ISDIR(st.st_mode))
        text = git_text(worktree, args, 64U * 1024U);
    json_object_object_add(out, "uncommitted_changes", text ? json_object_new_boolean(*text != 0) : NULL);
    if (text && *text)
        uncommitted_paths(out, worktree, text);
    free(text);
    free(worktree);
}

static const char *changes_branch(const struct rr *r)
{
    json_object *items = f_field(r->plan, "deliverables");
    json_object *first = rr_length(items) ? json_object_array_get_idx(items, 0) : NULL;
    json_object *step = plan_find(f_field(r->plan, "steps"), f_string(first, "step"));
    return f_string(f_field(step, "args"), "head");
}

static long long step_finished(const struct rr *r)
{
    json_object *items = f_field(r->plan, "deliverables");
    json_object *first = rr_length(items) ? json_object_array_get_idx(items, 0) : NULL;
    char attempt[F_PATH];
    long long at = 0;
    if (attempt_dir(r, f_string(first, "step"), attempt) && !epoch_at(attempt, "completed-at", &at))
        at = 0;
    return at;
}

/* The commit the run's agent step left on the worker head: the diff shows that
 * commit, which is what the checks ran on and what landing merges, and says
 * when the branch has moved on since. */
static void bind_verified(const struct rr *r, json_object *out, const char *branch, const char *base, const char *tip,
                          char *range, size_t size)
{
    char commit[65];
    int bound = plan_head_commit(r->run, r->plan, branch, commit);
    if (bound == -2)
        json_object_object_add(out, "checks_on_commit", json_object_new_boolean(false));
    if (bound == -3)
        json_object_object_add(out, "unchecked_commit", json_object_new_boolean(true));
    if (bound || snprintf(range, size, "%s..%s", base, commit) >= (int)size)
        return;
    f_string_add(out, "verified_commit", commit);
    json_object_object_add(out, "tip_moved", json_object_new_boolean(strcmp(tip, commit) != 0));
}

static json_object *review_changes(const struct rr *r)
{
    json_object *out = json_object_new_object();
    const char *branch = changes_branch(r);
    char head[F_PATH], range[256], ref[160], *base = NULL, *tip = NULL;
    char *args[] = {"rev-parse", "--verify", "--quiet", ref, NULL};
    copy_text_field(out, "branch", branch);
    if (!branch || !plan_id(branch) || !head_for_branch(r->project, branch, head) || !r->repo[0]) {
        f_string_add(out, "state", "unavailable: the worker head is no longer recorded");
        return out;
    }
    base = review_scalar(head, "base-ref");
    if (snprintf(ref, sizeof(ref), "refs/heads/%s^{commit}", branch) >= (int)sizeof(ref) ||
        !(task_hex(base, 40) || task_hex(base, 64)) || !(tip = git_text(r->repo, args, 128)) ||
        snprintf(range, sizeof(range), "%s..refs/heads/%s", base, branch) >= (int)sizeof(range)) {
        f_string_add(out, "state", "unavailable: the worker branch or its base commit is missing");
        free(base);
        free(tip);
        return out;
    }
    tip[strcspn(tip, "\r\n")] = 0;
    f_string_add(out, "state", "observed");
    f_string_add(out, "base", base);
    f_string_add(out, "tip", tip);
    bind_verified(r, out, branch, base, tip, range, sizeof(range));
    json_object_object_add(out, "commits", commit_rows(r->repo, range, step_finished(r)));
    json_object_object_add(out, "files", file_rows(r->repo, range));
    change_totals(out, r->repo, range);
    diff_text(out, r->repo, range);
    worktree_state(out, head);
    free(base);
    free(tip);
    return out;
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
    const char *branch = changes_branch(r);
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
    copy_text_field(out, "workflow", f_string(r.plan, "id"));
    copy_text_field(out, "objective", f_string(r.plan, "objective"));
    copy_text_field(out, "run_state", state);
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
