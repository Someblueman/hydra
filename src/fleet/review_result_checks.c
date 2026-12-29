#include "fleet/review_result.h"
#include "fleet/plan/plan_push.h"
#include "fleet/review_contract.h"
#include "fleet/review_result_internal.h"
#include <stdlib.h>
#include <string.h>

/* The checks, requirements and deliverables of a result under review. */

static json_object *deliverable_row(const struct rr *r, json_object *d)
{
    json_object *row = json_object_new_object(), *sealed = f_field(f_field(r->delivery, "deliverables"), f_string(d, "id"));
    char attempt[F_PATH], path[F_PATH];
    size_t total = 0;
    char *text = NULL;
    review_copy_text_field(row, "id", f_string(d, "id"));
    review_copy_text_field(row, "description", f_string(d, "description"));
    review_copy_text_field(row, "step", f_string(d, "step"));
    review_copy_text_field(row, "output", f_string(d, "output"));
    if (review_attempt_dir(r, f_string(d, "step"), attempt) && plan_id(f_string(d, "output")) &&
        snprintf(path, sizeof(path), "%s/artifacts/%s", attempt, f_string(d, "output")) < (int)sizeof(path))
        text = review_bounded_text(path, RR_TEXT, &total);
    f_string_add(row, "state", sealed ? "verified" : text ? "recorded_unverified" : "unavailable");
    if (text) {
        f_string_add(row, "text", text);
        f_int_add(row, "bytes", (long long)total);
        json_object_object_add(row, "truncated", json_object_new_boolean(total > RR_TEXT));
    }
    free(text);
    return row;
}

json_object *review_deliverables(const struct rr *r)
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
    if (!review_attempt_dir(r, f_string(check, "step"), attempt) || !plan_id(f_string(check, "report")) ||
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

json_object *review_requirements(const struct rr *r)
{
    json_object *rows = json_object_new_array(), *items = f_field(r->plan, "requirements");
    for (size_t i = 0; i < rr_length(items); i++) {
        json_object *item = json_object_array_get_idx(items, i), *row = json_object_new_object();
        review_copy_text_field(row, "id", f_string(item, "id"));
        review_copy_text_field(row, "criterion", f_string(item, "criterion"));
        review_copy_text_field(row, "check", f_string(item, "check"));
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
    review_copy_text_field(row, "head", f_string(args, "head"));
    if (json_object_is_type(argv, json_type_array))
        json_object_object_add(row, "argv", json_object_get(argv));
    review_copy_text_field(row, "exit_code", exit_code);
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
    if (!log[0] || !(text = review_bounded_text(log, RR_LOG, &total)))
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
    bool verified = false, has_attempt = review_attempt_dir(r, f_string(check, "step"), attempt);
    review_copy_text_field(row, "id", f_string(check, "id"));
    review_copy_text_field(row, "method", f_string(check, "method"));
    review_copy_text_field(row, "definition", f_string(check, "definition"));
    review_copy_text_field(row, "step", f_string(check, "step"));
    check_command(row, step, has_attempt ? attempt : NULL);
    report = check_report(r, check, &verified);
    review_copy_text_field(row, "verdict", f_string(report, "verdict"));
    review_copy_text_field(row, "evidence", f_string(report, "evidence"));
    json_object_object_add(row, "verified", json_object_new_boolean(verified));
    json_object_put(report);
    if (has_attempt)
        check_log(row, r, attempt);
    return row;
}

json_object *review_checks_detail(const struct rr *r)
{
    json_object *rows = json_object_new_array(), *items = f_field(r->plan, "checks");
    for (size_t i = 0; i < rr_length(items); i++)
        json_object_array_add(rows, check_row(r, json_object_array_get_idx(items, i)));
    return rows;
}
