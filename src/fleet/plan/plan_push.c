#define _POSIX_C_SOURCE 200809L
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/plan/plan_push.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/plan/plan_review.h"
#include "fleet/task/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Pushing the result of a plan, and the gate on its checks. A plan pushes one
 * exact commit, once, after everything that has to approve it, to a branch and
 * an address that the approved plan names. Hydra reads the checks of that
 * commit from GitHub and asks the user unless all of them are green. */

#define CHECKS_NAMED 20U
#define CHECKS_NAME 120
#define CHECKS_LIMIT (512U * 1024U)

static bool is(const char *text, const char *value) { return text && value && !strcmp(text, value); }
static json_object *args_of(json_object *step) { return f_field(step, "args"); }
static json_object *input_of(json_object *plan, const char *step, const char *name) {
    return f_field(f_field(f_field(f_field(f_field(plan, "data"), "steps"), step), "inputs"), name);
}

bool plan_push_step(json_object *step) { return is(f_string(step, "kind"), "exec") && f_field(args_of(step), "push"); }
bool plan_checks_step(json_object *step) { return is(f_string(step, "kind"), "exec") && f_field(args_of(step), "checks"); }
bool plan_checks_gate(json_object *step) { return plan_human(step) && f_field(args_of(step), "checks"); }

static bool branch_part(const char *part, size_t length) {
    return length && *part != '.' && part[length - 1] != '.' && (length < 5 || strncmp(part + length - 5, ".lock", 5) != 0);
}
static bool double_dot(const char *text, size_t length) {
    const char *found = strstr(text, "..");
    return found && (size_t)(found - text) < length;
}
static bool branch_characters(const char *text, size_t length) {
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._/-";
    return strspn(text, allowed) >= length && !double_dot(text, length);
}
static bool branch_name(const char *text, size_t length) {
    if (!length || length > PLAN_PUSH_BRANCH || *text == '-' || !branch_characters(text, length)) return false;
    if (length == 4 && !strncmp(text, "HEAD", 4)) return false;
    for (size_t start = 0, end; start <= length; start = end + 1) {
        for (end = start; end < length && text[end] != '/'; end++) continue;
        if (!branch_part(text + start, end - start)) return false;
    }
    return true;
}
bool plan_push_branch(const char *text, bool pattern) {
    size_t length = text ? strlen(text) : 0;
    if (!pattern || !length || text[length - 1] != '*') return length && branch_name(text, length);
    /* "feature/" and "x-" may stand before the star, and nothing at all. */
    if (--length == 0) return true;
    return branch_name(text, text[length - 1] == '/' ? length - 1 : length);
}
static bool matches(const char *pattern, const char *branch) {
    size_t length = strlen(pattern);
    if (length && pattern[length - 1] == '*') return !strncmp(pattern, branch, length - 1);
    return is(pattern, branch);
}

bool plan_push_recipe(json_object *args, const char *role, json_object *writes) {
    const char *const push[] = {"head", "push", "pull_request", "timeout", NULL}, *const checks[] = {"head", "checks", "timeout", NULL};
    json_object *request = f_field(args, "pull_request");
    if (!is(role, "verify") || json_object_array_length(writes)) return false;
    if (f_field(args, "checks")) return task_keys(args, checks) && plan_id(f_string(args, "checks"));
    return task_keys(args, push) && plan_push_branch(f_string(args, "push"), false) && (!request || json_object_is_type(request, json_type_boolean));
}

/* Whether a step may run after the push: nothing that changes or judges what
 * was pushed. */
static bool after_push(json_object *plan, json_object *step) {
    json_object *checks = f_field(plan, "checks");
    for (size_t i = 0; i < json_object_array_length(checks); i++)
        if (is(f_string(json_object_array_get_idx(checks, i), "step"), f_string(step, "id"))) return false;
    return !plan_commits(step) && !plan_review_step(step) && !plan_review_gate(step) && !plan_protect_gate(step) && !plan_push_step(step);
}
static void push_errors(json_object *plan, size_t at, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *steps = f_field(plan, "steps"), *step = json_object_array_get_idx(steps, at), *input = input_of(plan, f_string(step, "id"), "subject");
    const char *head = f_string(args_of(step), "head");
    int last = head ? plan_last_commit(steps, head, reach) : -1;
    if (last < 0 || !is(head, plan_result_head(plan)) || !is(f_string(input, "output"), "commit") ||
        !is(f_string(input, "step"), f_string(json_object_array_get_idx(steps, (size_t)last), "id")) ||
        !is(f_string(plan_output(plan, f_string(step, "id"), "pushed"), "type"), "object"))
        plan_error(errors, "steps.args.push", "invalid_push", "a push runs on the head of the plan's result, takes the commit output of the last agent or merge step there as its input subject, and declares an object output pushed");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        if (i == at || reach[at][i] || (reach[i][at] && after_push(plan, json_object_array_get_idx(steps, i)))) continue;
        plan_error(errors, "steps.needs", "early_push", "a push waits for every step that makes, checks, reviews or approves the work; only checks, questions and commands that check nothing may follow it, and a plan pushes once");
        return;
    }
}
static bool gate_of(json_object *steps, size_t at, bool reach[PLAN_STEPS][PLAN_STEPS]) {
    json_object *step = json_object_array_get_idx(steps, at);
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *gate = json_object_array_get_idx(steps, i);
        if (plan_checks_gate(gate) && is(f_string(args_of(gate), "checks"), f_string(step, "id")))
            return reach[i][at] && is(f_string(args_of(gate), "head"), f_string(args_of(step), "head"));
    }
    return false;
}
static void checks_errors(json_object *plan, size_t at, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *steps = f_field(plan, "steps"), *step = json_object_array_get_idx(steps, at), *input = input_of(plan, f_string(step, "id"), "pushed");
    json_object *push = plan_find(steps, f_string(args_of(step), "checks"));
    if (!plan_push_step(push) || !is(f_string(args_of(push), "head"), f_string(args_of(step), "head")) || !is(f_string(input, "output"), "pushed") ||
        !is(f_string(input, "step"), f_string(push, "id")) || !is(f_string(plan_output(plan, f_string(step, "id"), "verdict"), "type"), "object") || !gate_of(steps, at, reach))
        plan_error(errors, "steps.args.checks", "invalid_checks", "checks names the push step whose output pushed is its input pushed, on the same head, declares an object output verdict, and an approval-wait step that needs it names it in checks");
}
void plan_push_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors) {
    json_object *steps = f_field(plan, "steps");
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        if (plan_push_step(step)) push_errors(plan, i, reach, errors);
        else if (plan_checks_step(step)) checks_errors(plan, i, reach, errors);
        else if (plan_checks_gate(step) && !plan_checks_step(plan_find(steps, f_string(args_of(step), "checks"))))
            plan_error(errors, "steps.args.checks", "invalid_checks", "a gate with checks names the step that waits for them");
    }
}
void plan_push_allowed(json_object *plan, json_object *policy, json_object *errors) {
    json_object *steps = f_field(plan, "steps");
    const char *pattern = f_string(policy, "push");
    char message[768];
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        const char *branch = f_string(args_of(step), "push");
        if (!plan_push_step(step) || (pattern && matches(pattern, branch))) continue;
        (void)snprintf(message, sizeof(message), "the plan policy does not allow a push to %.200s%s%.200s; %sthe user can allow it with hydra plan policy --push <branch>",
                       branch, pattern ? ", only to " : "", pattern ? pattern : "", pattern ? "use such a name, or " : "");
        plan_error(errors, "steps.args.push", "push_not_allowed", message);
    }
}

/* The address without a user name or password in it: "https://a:b@host/x" is
 * shown and compared as "https://host/x". */
static bool remote_url(const char *worktree, char *out, size_t size) {
    char *argv[] = {(char *)"remote", (char *)"get-url", (char *)"--push", (char *)"--all", (char *)PLAN_PUSH_REMOTE, NULL};
    struct f_capture cap = {0};
    char *host, *at;
    bool found = !task_git(worktree, argv, &cap) && cap.out;
    size_t length = found ? strcspn(cap.out, "\r\n") : 0;
    /* A remote with several addresses would push to all of them. */
    found = found && length && !cap.out[length + strspn(cap.out + length, "\r\n")];
    if (found) {
        cap.out[length] = '\0';
        host = strstr(cap.out, "://");
        if (host && !strncmp(cap.out, "http", 4)) {
            host += 3; at = host + strcspn(host, "/");
            while (at > host && *at != '@') at--;
            if (*at == '@') memmove(host, at + 1, strlen(at + 1) + 1);
        }
        plan_clean(cap.out, false);
        found = strlen(cap.out) < size && !f_copy(out, size, cap.out);
    }
    f_capture_free(&cap);
    return found;
}
/* The host in "user@host:port". */
static bool host_name(const char *start, size_t length, char *host, size_t size) {
    const char *at = memchr(start, '@', length), *port;
    if (at) { length -= (size_t)(at + 1 - start); start = at + 1; }
    port = memchr(start, ':', length);
    if (port) length = (size_t)(port - start);
    if (!length || length >= size) return false;
    (void)snprintf(host, size, "%.*s", (int)length, start);
    return true;
}
/* "owner/name" from the path of an address, with or without .git. */
static bool repository_name(const char *path, char *name, size_t size) {
    size_t length;
    const char *slash;
    path += strspn(path, "/");
    length = strlen(path);
    while (length && path[length - 1] == '/') length--;
    if (length > 4 && !strncmp(path + length - 4, ".git", 4)) length -= 4;
    if (!length || length >= size) return false;
    (void)snprintf(name, size, "%.*s", (int)length, path);
    slash = strchr(name, '/');
    return slash && !strchr(slash + 1, '/') && plan_push_branch(name, false);
}
/* The host behind a name of the user's SSH configuration, as SSH reads it
 * without connecting, and GitHub's for its address on port 443. */
static void ssh_host(char *host, size_t size) {
    char *argv[] = {(char *)"ssh", (char *)"-G", host, NULL}, *found;
    struct f_capture cap = {0};
    if (host[0] != '-' && !f_run(argv, NULL, 0, 5, &cap) && !cap.status && !cap.timeout && cap.out && (found = strstr(cap.out, "\nhostname "))) {
        found += strlen("\nhostname "); found[strcspn(found, "\r\n")] = '\0';
        if (*found && strlen(found) < size && !found[strspn(found, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")]) (void)f_copy(host, size, found);
    }
    f_capture_free(&cap);
    if (is(host, "ssh.github.com")) (void)f_copy(host, size, "github.com");
}
bool plan_push_repository(const char *url, char *host, size_t host_size, char *name, size_t name_size) {
    const char *scheme = strstr(url, "://"), *start = scheme ? scheme + 3 : url, *path = start + strcspn(start, scheme ? "/" : ":");
    if (!*path || *start == '/' || *start == '.') return false;
    if (!host_name(start, (size_t)(path - start), host, host_size) || !repository_name(path + 1, name, name_size)) return false;
    if (!scheme || !strncmp(url, "ssh", 3) || !strncmp(url, "git+ssh", 7)) ssh_host(host, host_size);
    return true;
}
bool plan_push_bind(json_object *plan, const char *source, json_object *compiled, json_object *errors) {
    json_object *steps = f_field(plan, "steps"), *remote;
    char url[1024];
    size_t i = 0;
    while (i < json_object_array_length(steps) && !plan_push_step(json_object_array_get_idx(steps, i))) i++;
    if (i == json_object_array_length(steps)) return true;
    if (!remote_url(source, url, sizeof(url))) {
        plan_error(errors, "steps.args.push", "no_remote", "this repository has no remote named origin with one address to push to");
        return false;
    }
    remote = json_object_new_object();
    f_string_add(remote, "name", PLAN_PUSH_REMOTE); f_string_add(remote, "url", url);
    json_object_object_add(compiled, "remote", remote);
    return true;
}

static json_object *run_compiled(const char *run) {
    char path[F_PATH];
    return f_path(path, sizeof(path), run, "compiled.json") ? NULL : plan_read(path);
}
static json_object *refused(const char *command, const char *code, const char *message, const char *recovery) { return plan_failure(command, code, message, recovery); }
json_object *plan_push_target_cli(int argc, char **argv) {
    json_object *compiled = argc == 4 ? run_compiled(argv[1]) : NULL, *step = compiled ? plan_find(f_field(f_field(compiled, "plan"), "steps"), argv[2]) : NULL;
    char url[1024], host[256] = "-", name[256] = "-";
    bool same = plan_push_step(step) && remote_url(argv[3], url, sizeof(url)) && is(f_string(f_field(compiled, "remote"), "url"), url);
    if (same) {
        if (!plan_push_repository(url, host, sizeof(host), name, sizeof(name))) { (void)f_copy(host, sizeof(host), "-"); (void)f_copy(name, sizeof(name), "-"); }
        printf("%s\t%s\t%s\t%s\n", f_string(args_of(step), "push"), json_object_get_boolean(f_field(args_of(step), "pull_request")) ? "draft" : "-", host, name);
    }
    json_object_put(compiled);
    return same ? NULL : refused("workflow plan push-target", "remote_changed", "the address of origin is not the one in the approved plan; nothing was pushed", "check git remote get-url --push origin, then approve the plan again");
}
static json_object *print_record(json_object *record) {
    puts(json_object_to_json_string_ext(record, JSON_C_TO_STRING_PLAIN));
    json_object_put(record);
    return NULL;
}
json_object *plan_push_record_cli(int argc, char **argv) {
    json_object *compiled = argc == 6 ? run_compiled(argv[1]) : NULL, *step = compiled ? plan_find(f_field(f_field(compiled, "plan"), "steps"), argv[2]) : NULL, *out;
    char *end = NULL;
    long number = argc == 6 ? strtol(argv[4], &end, 10) : 0;
    if (!plan_push_step(step)) { json_object_put(compiled); return refused("workflow plan push-record", "invalid_step", "the run has no such push", "inspect the run directory"); }
    out = json_object_new_object();
    f_int_add(out, "schema_version", 1); f_string_add(out, "commit", argv[3]);
    f_string_add(out, "remote", PLAN_PUSH_REMOTE); f_string_add(out, "url", f_string(f_field(compiled, "remote"), "url"));
    f_string_add(out, "branch", f_string(args_of(step), "push"));
    json_object_object_add(out, "pull_request", number > 0 && end && !*end ? json_object_new_int64(number) : NULL);
    plan_clean(argv[5], false);
    json_object_object_add(out, "pull_request_url", strncmp(argv[5], "https://", 8) ? NULL : json_object_new_string(argv[5]));
    json_object_put(compiled);
    return print_record(out);
}
json_object *plan_push_read(const char *run, const char *step) {
    char attempt[F_PATH], path[F_PATH];
    if (plan_attempt_directory(run, step, attempt) || f_path(path, sizeof(path), attempt, "artifacts/pushed")) return NULL;
    return f_read_json(path, 16U * 1024U);
}
/* The title is the objective's first line, cut to what GitHub takes. */
static size_t title_length(const char *objective, size_t most) {
    size_t length = strcspn(objective, "\n");
    if (length <= most) return length;
    for (length = most; ((unsigned char)objective[length] & 0xC0U) == 0x80U; length--) continue;
    return length;
}
static char *request_body(json_object *plan, const char *run) {
    char *body = NULL; size_t size = 0;
    json_object *done = f_field(plan, "requirements");
    const char *slash = strrchr(run, '/');
    FILE *out = open_memstream(&body, &size);
    if (!out) return NULL;
    fprintf(out, "%s\n\nDone when:\n\n", f_string(plan, "objective"));
    for (size_t i = 0; i < json_object_array_length(done); i++) fprintf(out, "- %s\n", f_string(json_object_array_get_idx(done, i), "criterion"));
    fprintf(out, "\nPushed by Hydra from the plan %s, run %s.\n", f_string(plan, "id"), slash ? slash + 1 : run);
    if (fclose(out)) { free(body); return NULL; }
    plan_clean(body, true);
    return body;
}
json_object *plan_pull_request_text_cli(int argc, char **argv) {
    json_object *compiled = argc == 3 ? run_compiled(argv[1]) : NULL;
    char path[F_PATH], *body = compiled ? request_body(f_field(compiled, "plan"), argv[1]) : NULL;
    bool written = body && !f_path(path, sizeof(path), argv[2], "title") && !f_write(path, body, title_length(body, 160), true) &&
        !f_path(path, sizeof(path), argv[2], "body") && !f_write(path, body, strlen(body), true);
    free(body); json_object_put(compiled);
    return written ? NULL : refused("workflow plan pull-request-text", "not_written", "the pull request's text could not be written", "inspect the run directory");
}
json_object *plan_checks_target_cli(int argc, char **argv) {
    json_object *pushed = argc == 2 ? f_read_json(argv[1], 16U * 1024U) : NULL;
    const char *url = f_string(pushed, "url"), *commit = f_string(pushed, "commit");
    char host[256], name[256];
    bool found = url && commit && plan_push_repository(url, host, sizeof(host), name, sizeof(name));
    if (found) printf("%s\t%s\t%s\n", host, name, commit);
    json_object_put(pushed);
    return found ? NULL : refused("workflow plan checks-target", "no_repository", "the pushed address names no repository whose checks can be read", "read the checks where you pushed to");
}

struct tally { int64_t passed, failed, unfinished; json_object *failing; };
static void count_check(struct tally *t, const char *name, const char *state) {
    static const char *const passed[] = {"success", "neutral", "skipped"}, *const open[] = {"pending", "queued", "in_progress", "waiting", "requested", "expected"};
    char text[CHECKS_NAME + 1];
    for (size_t i = 0; i < sizeof(passed) / sizeof(*passed); i++) if (is(state, passed[i])) { t->passed++; return; }
    for (size_t i = 0; i < sizeof(open) / sizeof(*open); i++) if (is(state, open[i])) { t->unfinished++; return; }
    /* Anything else is not green: failed, cancelled, timed out or unknown. */
    if (t->failed++ >= (int64_t)CHECKS_NAMED) return;
    (void)f_format(text, sizeof(text), "%.*s", CHECKS_NAME, name ? name : "unnamed check");
    plan_clean(text, false);
    json_object_array_add(t->failing, json_object_new_string(text));
}
/* What GitHub counts but the pages do not hold may have failed. */
static void count_unseen(struct tally *t, json_object *answer, json_object *rows) {
    int64_t total = json_object_get_int64(f_field(answer, "total"));
    int64_t seen = json_object_is_type(rows, json_type_array) ? (int64_t)json_object_array_length(rows) : 0;
    if (total > seen) t->unfinished += total - seen;
}
static void count_runs(struct tally *t, json_object *answer) {
    json_object *rows = f_field(answer, "rows");
    size_t n = json_object_is_type(rows, json_type_array) ? json_object_array_length(rows) : 0;
    for (size_t i = 0; i < n; i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        const char *status = f_string(row, "status");
        count_check(t, f_string(row, "name"), status && strcmp(status, "completed") ? "pending" : f_string(row, "conclusion"));
    }
    count_unseen(t, answer, rows);
}
/* A workflow whose jobs do not exist yet, or that failed before it had any,
 * shows only in its suite. Other apps have an empty suite that never ends. */
static void count_suites(struct tally *t, json_object *answer) {
    json_object *rows = f_field(answer, "rows");
    for (size_t i = 0; json_object_is_type(rows, json_type_array) && i < json_object_array_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        const char *status = f_string(row, "status"), *app = f_string(row, "app"), *conclusion = f_string(row, "conclusion");
        bool jobs = json_object_get_int64(f_field(row, "runs")) > 0, actions = is(app, "github-actions");
        if (!jobs && !actions) continue;
        if (!is(status, "completed")) t->unfinished++;
        else if (!jobs && !is(conclusion, "success") && !is(conclusion, "skipped") && !is(conclusion, "neutral")) count_check(t, "a workflow that could not start", conclusion);
    }
    count_unseen(t, answer, rows);
}
json_object *plan_checks_verdict(const char *commit, json_object *suites, json_object *runs, json_object *statuses) {
    struct tally t = {0, 0, 0, json_object_new_array()};
    json_object *out = json_object_new_object();
    bool read = suites && runs && statuses;
    count_runs(&t, runs); count_runs(&t, statuses); count_suites(&t, suites);
    f_int_add(out, "schema_version", 1); f_string_add(out, "commit", commit);
    f_string_add(out, "verdict", t.failed ? "fail" : !read ? "unread" : t.unfinished ? "pending" : t.passed ? "pass" : "none");
    f_int_add(out, "passed", t.passed); f_int_add(out, "failed", t.failed); f_int_add(out, "unfinished", t.unfinished);
    json_object_object_add(out, "failing", t.failing);
    return out;
}
static enum f_presence answer_page(const char *directory, const char *name, json_object **value) {
    char path[F_PATH];
    enum f_presence presence;
    *value = NULL;
    if (f_path(path, sizeof(path), directory, name)) return F_BROKEN;
    presence = f_load_json(path, CHECKS_LIMIT, value);
    if (presence != F_FOUND || json_object_is_type(f_field(*value, "rows"), json_type_array)) return presence;
    json_object_put(*value);
    *value = NULL;
    return F_BROKEN;
}
/* GitHub's answer; the pages after the first are in NAME-2, NAME-3 and so on.
 * NULL when any page cannot be read: a part is not the answer. */
static json_object *answer(const char *directory, const char *name) {
    json_object *value, *more;
    char page[32];
    enum f_presence presence = answer_page(directory, name, &value);
    for (int number = 2; presence == F_FOUND; number++) {
        if (snprintf(page, sizeof(page), "%.16s-%d", name, number) >= (int)sizeof(page)) presence = F_BROKEN;
        else presence = answer_page(directory, page, &more);
        if (presence == F_BROKEN) { json_object_put(value); return NULL; }
        if (presence == F_MISSING) break;
        for (size_t i = 0; more && i < json_object_array_length(f_field(more, "rows")); i++)
            json_object_array_add(f_field(value, "rows"), json_object_get(json_object_array_get_idx(f_field(more, "rows"), i)));
        json_object_put(more);
    }
    return value;
}
json_object *plan_checks_verdict_cli(int argc, char **argv) {
    json_object *suites, *runs, *statuses, *out;
    if (argc != 3 || (!task_hex(argv[1], 40) && !task_hex(argv[1], 64))) return refused("workflow plan checks-verdict", "invalid_arguments", "use checks-verdict <commit> <directory>", PLAN_RECOVERY);
    suites = answer(argv[2], "suites"); runs = answer(argv[2], "runs"); statuses = answer(argv[2], "statuses");
    out = plan_checks_verdict(argv[1], suites, runs, statuses);
    json_object_put(suites); json_object_put(runs); json_object_put(statuses);
    return print_record(out);
}

static void failing_text(json_object *failing, int64_t failed, char *out, size_t size) {
    size_t n = json_object_is_type(failing, json_type_array) ? json_object_array_length(failing) : 0, used = 0, shown = 0;
    out[0] = '\0';
    for (; shown < n; shown++) {
        const char *name = f_text(json_object_array_get_idx(failing, shown));
        if (!name || used + strlen(name) + 40 > size) break;
        used += (size_t)snprintf(out + used, size - used, "%s%s", shown ? ", " : "", name);
    }
    if (failed > (int64_t)shown) (void)snprintf(out + used, size - used, "%s%lld more", shown ? " and " : "", (long long)failed - (long long)shown);
}
static void unfinished_text(long long open, long long passed, const char *commit, char *out, size_t size) {
    if (open) (void)snprintf(out, size, "%lld of %lld checks on commit %.12s did not finish in time; the others passed. Go on without them?", open, passed + open, commit);
    else (void)snprintf(out, size, "The checks on commit %.12s were green only in the last look before the time ran out; more may follow. Go on?", commit);
}
/* Asks about checks of this commit that are not all green. */
static void checks_text(json_object *verdict, const char *commit, char *out, size_t size) {
    const char *word = f_string(verdict, "verdict");
    long long passed = json_object_get_int64(f_field(verdict, "passed")), failed = json_object_get_int64(f_field(verdict, "failed")), open = json_object_get_int64(f_field(verdict, "unfinished"));
    char names[600];
    failing_text(f_field(verdict, "failing"), failed, names, sizeof(names));
    if (is(word, "fail")) (void)snprintf(out, size, "%lld of %lld checks failed on commit %.12s: %s. Go on anyway?", failed, passed + failed + open, commit, names);
    else if (is(word, "pending")) unfinished_text(open, passed, commit, out, size);
    else if (is(word, "none")) (void)snprintf(out, size, "No checks ran on commit %.12s. Go on without them?", commit);
    else (void)snprintf(out, size, "The checks of commit %.12s could not be read from GitHub. Go on without them?", commit);
}
int plan_checks_question(const char *run, json_object *gate, const char *commit, char *out, size_t size) {
    json_object *verdict = plan_review_read(run, f_string(args_of(gate), "checks"));
    const char *checked = f_string(verdict, "commit");
    int asks = verdict ? 1 : -1;
    if (!verdict) return asks;
    if (!is(checked, commit)) (void)snprintf(out, size, "The branch is on commit %.12s, but commit %.12s was pushed and checked. Go on?", commit, checked ? checked : "?");
    else if (is(f_string(verdict, "verdict"), "pass")) asks = 0;
    else checks_text(verdict, commit, out, size);
    json_object_put(verdict);
    return asks;
}

json_object *plan_policy_push_cli(int argc, char **argv) {
    json_object *policy = argc == 3 ? plan_read(argv[1]) : NULL;
    bool off = argc == 3 && !strcmp(argv[2], "off"), valid = policy && (off || plan_push_branch(argv[2], true));
    if (valid) {
        json_object_object_del(policy, "push");
        if (!off) f_string_add(policy, "push", argv[2]);
        return print_record(policy);
    }
    json_object_put(policy);
    return refused("workflow plan policy", "invalid_arguments", "name a branch, or a pattern that ends in *, such as 'hydra/*', or off", "run hydra plan policy --push <branch>");
}
