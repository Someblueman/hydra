#include "fleet/review_result.h"
#include "fleet/plan/plan.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* Presentation of review_result. Section headings are upper-case words at the
 * start of a line and diff lines are indented four spaces, so a terminal can
 * style them without a second protocol. Unknown values are named, never 0. */
struct out {
    void (*emit)(void *context, const char *line);
    void *context;
};

static void say(struct out *o, const char *format, ...)
{
    char line[8192];
    va_list args;
    va_start(args, format);
    (void)vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    o->emit(o->context, line);
}

static const char *text(json_object *object, const char *key, const char *fallback)
{
    const char *value = f_string(object, key);
    return value && *value ? value : fallback;
}

static bool number(json_object *object, const char *key, long long *out)
{
    json_object *value = f_field(object, key);
    if (!json_object_is_type(value, json_type_int))
        return false;
    *out = (long long)json_object_get_int64(value);
    return true;
}

static void count_text(json_object *object, const char *key, char *out, size_t size)
{
    long long n;
    int written;
    if (!number(object, key, &n))
        written = snprintf(out, size, "unknown");
    else if (n >= 1000000)
        written = snprintf(out, size, "%.2fM", (double)n / 1e6);
    else if (n >= 1000)
        written = snprintf(out, size, "%.1fk", (double)n / 1e3);
    else
        written = snprintf(out, size, "%lld", n);
    if (written < 0 || (size_t)written >= size)
        out[0] = 0;
}

static void duration_text(json_object *object, char *out, size_t size)
{
    long long seconds;
    int written;
    if (!number(object, "seconds", &seconds))
        written = snprintf(out, size, "time unknown");
    else if (seconds >= 60)
        written = snprintf(out, size, "%lldm %02llds", seconds / 60, seconds % 60);
    else
        written = snprintf(out, size, "%llds", seconds);
    if (written < 0 || (size_t)written >= size)
        out[0] = 0;
}

static void indented(struct out *o, const char *prefix, const char *body)
{
    const char *line = body;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        int n = (int)(end ? (size_t)(end - line) : strlen(line));
        say(o, "%s%.*s", prefix, n, line);
        line = end ? end + 1 : NULL;
    }
}

static const char *verdict_word(const char *verdict)
{
    if (!strcmp(verdict, "pass"))
        return "PASS (verified)";
    if (!strcmp(verdict, "fail"))
        return "FAILED";
    if (!strcmp(verdict, "not_verified"))
        return "NOT VERIFIED";
    if (!strcmp(verdict, "pending"))
        return "PENDING (run not finished)";
    return "UNKNOWN";
}

static void header(struct out *o, json_object *result)
{
    say(o, "RESULT  %s  -  verdict %s  -  run %s", text(result, "workflow", "unnamed plan"),
        verdict_word(text(result, "verdict", "unknown")), text(result, "run_state", "state unknown"));
    say(o, "Objective: %s", text(result, "objective", "not recorded"));
}

static void deliverables(struct out *o, json_object *rows)
{
    say(o, "");
    say(o, "WHAT WAS PRODUCED");
    if (!rr_length(rows))
        say(o, "  The plan declares no deliverable.");
    for (size_t i = 0; i < rr_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        long long bytes = 0;
        bool sized = number(row, "bytes", &bytes);
        say(o, "  %s - %s (step %s, %s)", text(row, "id", "?"), text(row, "description", "no description"),
            text(row, "step", "?"), text(row, "state", "unavailable"));
        if (sized)
            say(o, "    %lld bytes%s", bytes,
                json_object_get_boolean(f_field(row, "truncated")) ? "; the first 4096 are shown" : "");
        if (f_string(row, "text"))
            indented(o, "    | ", f_string(row, "text"));
    }
}

static const char *requirement_word(const char *state)
{
    if (!strcmp(state, "pass"))
        return "PASS   ";
    if (!strcmp(state, "fail"))
        return "FAIL   ";
    if (!strcmp(state, "pending"))
        return "PENDING";
    if (!strcmp(state, "unverified"))
        return "UNVERIFIED";
    return "NOT REPORTED";
}

static void requirements(struct out *o, json_object *rows)
{
    say(o, "");
    say(o, "WHAT WAS CHECKED");
    if (!rr_length(rows))
        say(o, "  The plan declares no requirement.");
    for (size_t i = 0; i < rr_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        say(o, "  %s %s - %s (check: %s)", requirement_word(text(row, "state", "")), text(row, "id", "?"),
            text(row, "criterion", "no criterion"), text(row, "check", "?"));
    }
}

static void argv_text(json_object *row, char *out, size_t size)
{
    json_object *argv = f_field(row, "argv");
    if (json_object_is_type(argv, json_type_array))
        plan_argv_text(argv, out, size);
    else
        (void)snprintf(out, size, "not recorded");
}

static void marker_line(struct out *o, long long pass, long long fail, long long ok, long long not_ok)
{
    char line[160] = "    Output markers:";
    size_t used = strlen(line);
    const long long counts[] = {pass, fail, ok, not_ok};
    const char *const names[] = {"[PASS]", "[FAIL]", "ok", "not ok"};
    for (size_t i = 0; i < 4; i++) {
        int written;
        if (!counts[i])
            continue;
        written = snprintf(line + used, sizeof(line) - used, "%s %lld %s", used > 20 ? "," : "", counts[i], names[i]);
        if (written < 0 || (size_t)written >= sizeof(line) - used)
            break;
        used += (size_t)written;
    }
    say(o, "%s", line);
}

static void check_output(struct out *o, json_object *row)
{
    json_object *summary = f_field(row, "summary"), *counts = f_field(summary, "counts"), *lines = f_field(summary, "lines");
    long long pass = 0, fail = 0, ok = 0, not_ok = 0, bytes = 0;
    bool any = false;
    any = number(counts, "pass", &pass) || any;
    any = number(counts, "fail", &fail) || any;
    any = number(counts, "ok", &ok) || any;
    any = number(counts, "not_ok", &not_ok) || any;
    if (!f_string(row, "log")) {
        say(o, "    Output: not recorded");
        return;
    }
    if (any)
        marker_line(o, pass, fail, ok, not_ok);
    if (rr_length(lines))
        say(o, "    Summary lines from the output:");
    for (size_t i = 0; i < rr_length(lines); i++)
        say(o, "      %s", f_text(json_object_array_get_idx(lines, i)));
    if (!any && !rr_length(lines))
        say(o, "    No test summary lines were recognised in the output.");
    (void)number(row, "log_bytes", &bytes);
    say(o, "    Full log (%lld bytes): press L - %s", bytes, f_string(row, "log"));
}

static void checks(struct out *o, json_object *rows)
{
    char command[2048];
    say(o, "");
    say(o, "HOW IT WAS VERIFIED");
    for (size_t i = 0; i < rr_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        argv_text(row, command, sizeof(command));
        say(o, "  Check %s (%s): %s", text(row, "id", "?"), text(row, "method", "?"), text(row, "definition", ""));
        say(o, "    Ran: %s%s", command, strstr(command, "@input/") ? "  (@input/NAME is the run's sealed copy of that input)" : "");
        say(o, "    On head %s in step %s, exit code %s", text(row, "head", "unknown"), text(row, "step", "?"),
            text(row, "exit_code", "not recorded"));
        say(o, "    Report: %s%s - %s", text(row, "verdict", "no report"),
            json_object_get_boolean(f_field(row, "verified")) ? " (verified)" : " (not verified)",
            text(row, "evidence", "no evidence text"));
        check_output(o, row);
    }
}

static void agent_line(struct out *o, json_object *agent)
{
    char in[32], cached[32], out[32], cost[48];
    json_object *value = f_field(agent, "cost_usd");
    count_text(agent, "tokens_in", in, sizeof(in));
    count_text(agent, "tokens_cached", cached, sizeof(cached));
    count_text(agent, "tokens_out", out, sizeof(out));
    if (json_object_is_type(value, json_type_double) || json_object_is_type(value, json_type_int))
        (void)snprintf(cost, sizeof(cost), "cost $%.4f", json_object_get_double(value));
    else
        (void)snprintf(cost, sizeof(cost), "cost not reported");
    say(o, "      agent %s, version %s, model %s, effort %s", text(agent, "profile", "unknown"),
        text(agent, "executable_version", "not recorded"), text(agent, "model", "not recorded"),
        text(agent, "effort", "not recorded"));
    say(o, "      tokens in %s, cached %s, out %s; %s", in, cached, out, cost);
}

/* Who reviewed which commit, and how independent that was. */
static void review_line(struct out *o, json_object *review)
{
    json_object *independent = f_field(review, "independent");
    const char *verdict = text(review, "verdict", "none"), *commit = text(review, "commit", "unknown");
    say(o, "      %s %s commit %.12s; %s", text(review, "reviewer", "the reviewer"),
        !strcmp(verdict, "approve") ? "approves" : !strcmp(verdict, "reject") ? "rejects" : "gave no verdict on", commit,
        !independent ? "whether another model wrote the work is unknown"
        : json_object_get_boolean(independent) ? "another model wrote the work" : "the same model wrote the work");
    if (*text(review, "reason", ""))
        say(o, "      %s", f_string(review, "reason"));
}

/* What left this machine, and what GitHub said about it. */
static void push_lines(struct out *o, json_object *pushed, json_object *checks)
{
    long long request = 0, passed = 0, failed = 0, unfinished = 0;
    if (pushed) {
        say(o, "      pushed commit %.12s to %s on %s (%s)", text(pushed, "commit", "unknown"), text(pushed, "branch", "?"),
            text(pushed, "remote", "origin"), text(pushed, "url", "unknown address"));
        if (number(pushed, "pull_request", &request))
            say(o, "      pull request %lld: %s", request, text(pushed, "pull_request_url", ""));
    }
    if (!checks)
        return;
    (void)number(checks, "passed", &passed);
    (void)number(checks, "failed", &failed);
    (void)number(checks, "unfinished", &unfinished);
    say(o, "      checks: %lld passed, %lld failed, %lld not finished, on commit %.12s", passed, failed, unfinished, text(checks, "commit", "unknown"));
}

static void opinion_line(struct out *o, json_object *row)
{
    if (f_string(row, "skipped"))
        say(o, "      not needed: %s", f_string(row, "skipped"));
    else if (f_field(row, "review"))
        review_line(o, f_field(row, "review"));
}

/* The question, and the answer with the one commit it is about. */
static void answer_line(struct out *o, json_object *row)
{
    const char *decision = f_string(row, "decision"), *commit = f_string(row, "commit");
    say(o, "      asked: %s", f_string(row, "question"));
    if (decision)
        say(o, "      %s by %s on commit %.12s", !strcmp(decision, "approve") ? "approved" : "rejected",
            text(row, "decided_by", "the user"), commit ? commit : "unknown");
    else
        say(o, "      not answered%s%.12s", commit ? "; it is about commit " : "", commit ? commit : "");
}

static void steps(struct out *o, json_object *rows)
{
    say(o, "");
    say(o, "STEPS  (state, duration, attempts)");
    for (size_t i = 0; i < rr_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        char duration[32];
        duration_text(row, duration, sizeof(duration));
        say(o, "  %-18s %-6s %-10s %-12s attempts %s%s%s", text(row, "id", "?"),
            f_string(row, "question") ? "human" : text(row, "kind", "?"),
            f_string(row, "skipped") ? "skipped" : text(row, "state", "unknown"), duration, text(row, "attempts", "?"), f_string(row, "head") ? ", head " : "",
            text(row, "head", ""));
        opinion_line(o, row);
        push_lines(o, f_field(row, "pushed"), f_field(row, "github_checks"));
        if (f_string(row, "question"))
            answer_line(o, row);
        if (f_field(row, "agent"))
            agent_line(o, f_field(row, "agent"));
        if (f_string(row, "reason"))
            indented(o, "      ", f_string(row, "reason"));
    }
}

static long long total(json_object *changes, const char *key)
{
    return json_object_get_int64(f_field(changes, key));
}

/* The lists are bounded: say how much of the change they leave out. */
static void omitted(struct out *o, size_t shown, long long all, const char *what)
{
    if (all > (long long)shown)
        say(o, "  ... %lld more %s not listed", all - (long long)shown, what);
}

static void commits(struct out *o, json_object *rows)
{
    size_t later = 0;
    for (size_t i = 0; i < rr_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        bool after = json_object_get_boolean(f_field(row, "after_step"));
        later += after;
        say(o, "  commit %s  %s  (%s)%s", text(row, "commit", "?"), text(row, "subject", ""), text(row, "author", "?"),
            after ? "  [made after the step finished]" : "");
    }
    if (later)
        say(o, "  Note: %zu commit%s landed on the branch after the step finished.", later, later == 1 ? "" : "s");
}

static void uncommitted(struct out *o, json_object *changes)
{
    json_object *paths = f_field(changes, "uncommitted_paths");
    int count = json_object_get_int(f_field(changes, "uncommitted_count"));
    if (!json_object_get_boolean(f_field(changes, "uncommitted_changes")))
        return;
    say(o, "  Not landable as is: the worker head has %d uncommitted or untracked path%s that branch %s does not contain",
        count, count == 1 ? "" : "s", text(changes, "branch", "?"));
    say(o, "  (not in the diff below; landing the branch now would leave %s behind):", count == 1 ? "it" : "them");
    for (size_t i = 0; i < rr_length(paths); i++)
        say(o, "    %s", f_text(json_object_array_get_idx(paths, i)));
    if (count > (int)rr_length(paths))
        say(o, "    ... and %d more", count - (int)rr_length(paths));
}

static void moved(struct out *o, json_object *changes)
{
    if (json_object_get_boolean(f_field(changes, "tip_moved")))
        say(o, "  Note: the branch has moved to %.12s since the checks ran; landing refuses until it is back at the verified commit.",
            text(changes, "tip", "?"));
    if (f_field(changes, "checks_on_commit") && !json_object_get_boolean(f_field(changes, "checks_on_commit")))
        say(o, "  Note: a command ran on another commit than the one the agent step left, or a check on uncommitted changes, so no commit of this run is verified.");
    if (f_field(changes, "unchecked_commit"))
        say(o, "  Note: no check covers the commit the last agent step left on this branch, so it is not verified and cannot be landed.");
}

static void changes(struct out *o, json_object *changes)
{
    json_object *files = f_field(changes, "files"), *rows = f_field(changes, "commits");
    long long commit_count = total(changes, "commit_count"), file_count = total(changes, "file_count");
    const bool verified = f_string(changes, "verified_commit") != NULL;
    say(o, "");
    if (strcmp(text(changes, "state", ""), "observed")) {
        say(o, "CHANGES ON %s", text(changes, "branch", "the worker branch"));
        say(o, "  %s", text(changes, "state", "unavailable"));
        return;
    }
    say(o, "CHANGES ON %s  (%lld commit%s, %lld file%s, +%lld -%lld; the %s)", text(changes, "branch", "?"),
        commit_count, commit_count == 1 ? "" : "s", file_count, file_count == 1 ? "" : "s",
        total(changes, "lines_added"), total(changes, "lines_deleted"),
        verified ? "commit the checks ran on" : "branch as it is now");
    say(o, "  Base %.12s -> %s %.12s", text(changes, "base", "?"), verified ? "verified commit" : "tip", text(changes, verified ? "verified_commit" : "tip", "?"));
    moved(o, changes);
    commits(o, rows);
    omitted(o, rr_length(rows), commit_count, "commits");
    uncommitted(o, changes);
    for (size_t i = 0; i < rr_length(files); i++) {
        json_object *row = json_object_array_get_idx(files, i);
        say(o, "  file  +%-5s -%-5s %s", text(row, "added", "?"), text(row, "deleted", "?"), text(row, "path", "?"));
    }
    omitted(o, rr_length(files), file_count, "files");
    if (!f_string(changes, "diff"))
        return;
    say(o, "");
    say(o, "DIFF  %s", json_object_get_boolean(f_field(changes, "diff_truncated")) ? "(bounded; the first part is shown)"
                                                                               : "(complete)");
    indented(o, "    ", f_string(changes, "diff"));
}

static void next(struct out *o, json_object *next, const char *verdict)
{
    json_object *cleanup = f_field(next, "cleanup"), *landed = f_field(next, "landed");
    say(o, "");
    say(o, "NEXT");
    if (landed) {
        say(o, "  Landed: commit %.12s was merged into %s as %.12s; nothing was pushed.", text(landed, "commit", "?"),
            text(landed, "into", "?"), text(landed, "merge", "?"));
    } else if (f_string(next, "keep")) {
        say(o, "  Not landable as is. To keep the worker's uncommitted and untracked work, commit it on its branch");
        say(o, "  (review git status there first) and run the plan's checks again; landing takes only a verified commit:");
        say(o, "    %s", f_string(next, "keep"));
    } else if (f_string(next, "land")) {
        say(o, "  %s, a local merge of the verified commit after you confirm; nothing is pushed:",
            strcmp(verdict, "pass") ? "Once a run verifies it, land it into your current branch" : "Land it into your current branch");
        say(o, "    %s", f_string(next, "land"));
        say(o, json_object_get_boolean(f_field(next, "lands_merged_heads")) ?
                   "  That removes the worker head and the heads merged into it, and keeps their branches." :
                   "  That removes the worker head and keeps its branch.");
    }
    if (rr_length(cleanup))
        say(o, "  Then remove the plan's other heads (each refuses while its worktree has uncommitted or untracked files):");
    for (size_t i = 0; i < rr_length(cleanup); i++)
        say(o, "    %s", f_text(json_object_array_get_idx(cleanup, i)));
    say(o, "  Dismiss: Esc returns to the attention list, where s marks the item seen.");
}

void review_result_text(json_object *result, void (*emit)(void *context, const char *line), void *context)
{
    struct out o = {emit, context};
    header(&o, result);
    deliverables(&o, f_field(result, "deliverables"));
    requirements(&o, f_field(result, "requirements"));
    checks(&o, f_field(result, "checks"));
    steps(&o, f_field(result, "steps"));
    changes(&o, f_field(result, "changes"));
    next(&o, f_field(result, "next"), text(result, "verdict", ""));
    say(&o, "");
}
