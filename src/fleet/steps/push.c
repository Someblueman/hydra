#include "fleet/plan/plan_push.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Pushing a plan's result, and waiting for the checks of the pushed commit.
 * What is pushed, where and when is fixed by the approved plan (plan_push.h). */

/* What an address in an error of git may carry before its host. */
static void hide_passwords(char *text) {
    for (char *at = strstr(text, "//"); at; at = strstr(at + 2, "//")) {
        size_t length = strcspn(at + 2, "/@ \n");
        if (at[2 + length] == '@') memmove(at + 2, at + 3 + length, strlen(at + 3 + length) + 1);
    }
}
static long seconds_of(const char *name, long usual) {
    const char *text = getenv(name); long value;
    return text && wdr_number(text, &value) && value > 0 && value <= 86400 ? value : usual;
}

/* --- GitHub --- */

static void print_lines(const char *text, int most) {
    for (; *text && most--; text += strspn(text, "\n")) { size_t length = strcspn(text, "\n"); fprintf(stderr, "%.*s\n", (int)length, text); text += length; }
}
#define GH_WORDS 24
#define GH_MISSING 127
struct github { const struct plan_push_target *target; long seconds; };
/* What gh api answers in *answer, to free; its exit status. */
static int ask(const struct github *github, const char *const words[], char **answer) {
    char *argv[GH_WORDS] = {(char *)"gh", (char *)"api", (char *)"--hostname", (char *)github->target->host}; struct f_capture cap = {0}; size_t count = 0; int status;
    *answer = NULL;
    for (; words[count] && count + 5 < GH_WORDS; count++) argv[count + 4] = (char *)words[count];
    if (words[count] || f_run(argv, NULL, 0, (unsigned)github->seconds, &cap)) { f_capture_free(&cap); return 1; }
    status = cap.status;
    if (!status) { *answer = cap.out; cap.out = NULL; }
    else if (status != GH_MISSING && cap.err) print_lines(cap.err, 3);
    f_capture_free(&cap);
    return status;
}
static bool needs_github(const char *what) { fprintf(stderr, "%s the GitHub CLI (gh) and a repository on GitHub.\n", what); return false; }

/* --- the pull request --- */

/* Whether GitHub answers for this address is known before anything is pushed. */
static bool default_branch(const struct github *github, char base[256]) {
    char path[300]; const char *const words[] = {path, "--jq", ".default_branch", NULL}; char *answer; int status; bool known;
    if (!*github->target->host || f_format(path, sizeof(path), "repos/%s", github->target->name)) return needs_github("A pull request needs");
    status = ask(github, words, &answer);
    if (status == GH_MISSING) return needs_github("A pull request needs");
    if (answer) answer[strcspn(answer, "\n")] = '\0';
    known = answer && *answer && !f_copy(base, 256, answer);
    free(answer);
    return known;
}
/* "<number><TAB><address>" */
struct request { long number; char url[1024]; };
static bool read_request(char *answer, struct request *request) {
    char *tab = strchr(answer, '\t');
    answer[strcspn(answer, "\n")] = '\0';
    if (tab) *tab++ = '\0';
    if (!wdr_number(answer, &request->number) || !tab || f_copy(request->url, sizeof(request->url), tab)) { fputs("GitHub's answer was not understood.\n", stderr); return false; }
    plan_clean(request->url, false);
    return true;
}
static bool open_request(const struct github *github, const struct step *step, const char *base, char **answer) {
    char directory[F_PATH], path[300], head[PLAN_PUSH_BRANCH + 8], onto[264], title[F_PATH + 16], body[F_PATH + 16]; bool opened;
    const char *const words[] = {"-X", "POST", path, "-f", head, "-f", onto, "-F", "draft=true", "-F", title, "-F", body, "--jq", "[.number, .html_url] | @tsv", NULL};
    if (!step_file(step, "pull-request", directory) || f_mkdirs(directory) || f_format(path, sizeof(path), "repos/%s/pulls", github->target->name)
        || f_format(head, sizeof(head), "head=%s", github->target->branch) || f_format(onto, sizeof(onto), "base=%s", base)
        || f_format(title, sizeof(title), "title=@%s/title", directory) || f_format(body, sizeof(body), "body=@%s/body", directory)) return false;
    opened = plan_pull_request_text(step->run.dir, directory) && !ask(github, words, answer);
    (void)f_remove_tree(directory);
    return opened;
}
/* The open pull request of the branch, which is opened as a draft when there
 * is none. */
static bool find_request(const struct github *github, const struct step *step, const char *base, struct request *request) {
    const char *name = github->target->name, *branch = github->target->branch; char path[800], *answer = NULL; bool found;
    const char *const words[] = {path, "--jq", ".[0] // empty | [.number, .html_url] | @tsv", NULL};
    if (!strcmp(base, branch)) { fprintf(stderr, "%s is the default branch of %s.\n", branch, name); return false; }
    if (f_format(path, sizeof(path), "repos/%s/pulls?state=open&head=%.*s:%s", name, (int)strcspn(name, "/"), name, branch) || ask(github, words, &answer)) return false;
    if (answer && !*answer) { free(answer); answer = NULL; if (!open_request(github, step, base, &answer)) return false; }
    found = answer && read_request(answer, request);
    free(answer);
    return found;
}
/* The number with the head, where hydra list and the control centre look. */
static void note_request(const struct step *step, long number) {
    struct f_head head; char lock[96];
    if (!f_head_of_branch(step->head, &head) || f_format(lock, sizeof(lock), "state_%s", head.project) || !f_lock(lock, "push")) return;
    if (!f_record_put_number(head.directory, "pr", number)) fputs("The number could not be saved with the head.\n", stderr);
    f_unlock(lock);
}

/* --- the push --- */

/* Hooks are off, as for every commit and merge Hydra makes in a plan: they may
 * be the plan's own work. Never by force. */
static bool push(const struct step *step, const char *commit, const char *branch) {
    static const char *const elsewhere[] = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_COMMON_DIR"};
    char what[PLAN_PUSH_BRANCH + 100]; struct f_capture cap = {0}; bool pushed;
    char *argv[] = {(char *)"git", (char *)"-C", (char *)step->tree, (char *)"-c", (char *)"core.hooksPath=/dev/null", (char *)"push", (char *)"--no-follow-tags",
        (char *)"--recurse-submodules=no", (char *)PLAN_PUSH_REMOTE, what, NULL};
    if (f_format(what, sizeof(what), "%s:refs/heads/%s", commit, branch) || setenv("GIT_TERMINAL_PROMPT", "0", 1)) return false;
    for (size_t i = 0; i < sizeof(elsewhere) / sizeof(*elsewhere); i++) (void)unsetenv(elsewhere[i]);
    pushed = !f_run(argv, NULL, 0, (unsigned)strtoul(step->row.field[ROW_TIMEOUT], NULL, 10), &cap) && !cap.status;
    if (!pushed) {
        if (cap.err) hide_passwords(cap.err);
        fprintf(stderr, "Git could not push commit %s to %s on origin:\n%s%s", commit, branch, cap.err ? cap.err : "", cap.timeout ? "It took too long.\n" : "");
    }
    f_capture_free(&cap);
    return pushed;
}
static bool save(const struct step *step, const char *name, json_object *output) {
    char path[F_PATH]; struct hydra_text text = {0}; char *line; bool saved;
    if (output) hydra_text_format(&text, "%s\n", json_object_to_json_string_ext(output, JSON_C_TO_STRING_PLAIN));
    line = output ? hydra_text_take(&text) : NULL;
    saved = line && !f_path(path, sizeof(path), step->outputs, name) && !f_write(path, line, strlen(line), true);
    free(line); json_object_put(output);
    return saved;
}
static bool nothing_pushed(const char *why) { fprintf(stderr, "%s Nothing was pushed.\n", why); return false; }
static bool ready(const struct step *step, const char *commit, struct plan_push_target *target) {
    static const char *const args[] = {"rev-parse", "HEAD", NULL}; char *head = git_answer(step->tree, args), why[F_PATH]; bool there = head && !strcmp(head, commit);
    free(head);
    if (!there) return !f_format(why, sizeof(why), "Branch %s is not on commit %s any more.", step->head, commit) && nothing_pushed(why);
    return plan_push_target(step->run.dir, step->id, step->tree, target) || nothing_pushed("The address of origin is not the one in the plan you approved.");
}
int step_push(struct step *step) {
    struct plan_push_target target = {0}; struct github github = {&target, seconds_of("HYDRA_PR_TIMEOUT_SECONDS", 20)}; struct request request = {0};
    char commit[80], base[256];
    f_record_copy(step->inputs, "subject", commit, sizeof(commit));
    if (!ready(step, commit, &target)) return 1;
    if (target.request && !default_branch(&github, base)) return nothing_pushed("The plan opens a pull request, which is not possible here.") ? 0 : 1;
    if (!push(step, commit, target.branch)) return 1;
    printf("Pushed commit %s to %s on origin.\n", commit, target.branch);
    if (target.request) {
        if (!find_request(&github, step, base, &request)) { fprintf(stderr, "The commit is pushed to %s, but no pull request was opened.\n", target.branch); return 1; }
        note_request(step, request.number);
        printf("Pull request %ld: %s\n", request.number, request.url);
    }
    struct plan_pushed pushed = {commit, request.url, request.number};
    return save(step, "pushed", plan_push_record(step->run.dir, step->id, &pushed)) ? 0 : 1;
}

/* --- the checks --- */

/* Up to 1000 rows. A page that cannot be read leaves out all of them, and an
 * answer that is left out never counts as green. */
static json_object *rows(const struct github *github, const char *commit, const char *what, const char *program, bool *missing) {
    json_object *all = NULL; int64_t total = 1;
    for (int page = 1; page <= 10 && (int64_t)(page - 1) * 100 < total; page++) {
        char path[600], more[32] = "", *answer; const char *const words[] = {path, "--jq", program, NULL}; int status; bool good;
        if ((page > 1 && f_format(more, sizeof(more), "&page=%d", page)) || f_format(path, sizeof(path), "repos/%s/commits/%s/%s?per_page=100%s", github->target->name, commit, what, more)) break;
        status = ask(github, words, &answer);
        *missing = *missing || status == GH_MISSING;
        good = plan_checks_page(&all, answer);
        free(answer);
        if (!good) return NULL;
        total = json_object_get_int64(f_field(all, "total"));
    }
    return all;
}
static json_object *look(const struct github *github, const char *commit, bool *missing) {
    json_object *suites = rows(github, commit, "check-suites", "{total: .total_count, rows: [.check_suites[] | {app: .app.slug, status, conclusion, runs: .latest_check_runs_count}]}", missing);
    json_object *runs = *missing ? NULL : rows(github, commit, "check-runs", "{total: .total_count, rows: [.check_runs[] | {name: .name[0:200], status, conclusion}]}", missing);
    json_object *statuses = *missing ? NULL : rows(github, commit, "status", "{total: .total_count, rows: [.statuses[] | {name: .context[0:200], conclusion: .state}]}", missing);
    json_object *verdict = plan_checks_verdict(commit, suites, runs, statuses);
    json_object_put(suites); json_object_put(runs); json_object_put(statuses);
    return verdict;
}
static bool says(json_object *verdict, const char *word) { const char *now = f_string(verdict, "verdict"); return now && !strcmp(now, word); }
/* How often no check at all may be found. */
#define EMPTY_LOOKS 9
struct watch { json_object *last; int empty; bool confirmed; };
/* Whether this look is the last one; a green one has to come twice, as a
 * workflow may still add some. */
static bool decided(struct watch *watch, json_object *now) {
    bool same = watch->last && json_object_equal(watch->last, now);
    if (!same) { puts(json_object_to_json_string_ext(now, JSON_C_TO_STRING_PLAIN)); (void)fflush(stdout); }
    json_object_put(watch->last); watch->last = now;
    watch->confirmed = same && says(now, "pass");
    return says(now, "fail") || watch->confirmed || (says(now, "none") && ++watch->empty >= EMPTY_LOOKS);
}
static bool wait_until(time_t next, time_t end) {
    if (next >= end) return false;
    while (!f_stopped && time(NULL) < next) f_pause(200);
    return !f_stopped;
}
/* Whatever the result, the step succeeds: the gate behind it asks the user
 * unless all checks passed. */
int step_checks(struct step *step) {
    struct plan_push_target target = {0}; struct github github = {&target, seconds_of("HYDRA_PR_TIMEOUT_SECONDS", 20)}; struct watch watch = {0};
    long pause = seconds_of("HYDRA_PLAN_CHECKS_SECONDS", 20); time_t end = time(NULL) + (time_t)strtol(step->row.field[ROW_TIMEOUT], NULL, 10);
    char pushed[F_PATH], commit[65]; bool missing;
    if (f_path(pushed, sizeof(pushed), step->inputs, "pushed")) return 1;
    missing = !plan_checks_target(pushed, &target, commit);
    if (missing) watch.last = plan_checks_verdict(commit, NULL, NULL, NULL);
    else while (!decided(&watch, look(&github, commit, &missing)) && !missing && wait_until(time(NULL) + (time_t)pause, end)) continue;
    if (missing) (void)needs_github("Checks need");
    if (f_stopped) { json_object_put(watch.last); return 143; }
    /* One green look at the very end is not enough. */
    if (says(watch.last, "pass") && !watch.confirmed) f_string_add(watch.last, "verdict", "pending");
    return save(step, "verdict", watch.last) ? 0 : 1;
}
