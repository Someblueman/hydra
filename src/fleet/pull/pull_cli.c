#define _XOPEN_SOURCE 700
#include "fleet/pull/pull.h"
#include "fleet/agent/agent.h"
#include "fleet/head/head.h"
#include "fleet/head/helper.h"
#include "fleet/head/spawn.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HELP "run hydra pr --help"
#define REPLY_SECONDS 180

static struct f_caller by = {.command = "pr"};

/* --- showing the record --- */

static long long number(const char *text) { return strtoll(text, NULL, 10); }
static void print_summary(const struct pull_record *r) {
    printf("PR #%s %s%s, review: ", r->number, r->state, number(r->draft) ? " (draft)" : "");
    if (!strcmp(r->review, "-")) fputs("no decision", stdout);
    else for (const char *at = r->review; *at; at++) putchar(*at == '_' ? ' ' : *at);
    printf("\n%s\nChecks: %s passed, %s failed, %s unfinished\n", r->url, r->checks[0], r->checks[1], r->checks[2]);
    for (size_t i = 0; i < r->count; i++) {
        const char *const *part = r->items[i].part; bool where = *part[PULL_WHERE] && strncmp(part[PULL_WHERE], "job ", 4);
        printf("  [%s] %s: %s%s%s\n", part[PULL_MARK], part[PULL_GROUP], part[PULL_TITLE], where ? ", " : "", where ? part[PULL_WHERE] : "");
    }
    printf("Read from GitHub %lld seconds ago\n", (long long)time(NULL) - number(r->read_at));
}
/* The escapes of a row are also JSON's; only the quote is not escaped. */
static void print_field(const char *text) {
    putchar('"');
    for (; *text; text++) { if (*text == '"') putchar('\\'); putchar(*text); }
    putchar('"');
}
static void print_item(const struct pull_item *item) {
    static const char *const names[PULL_PARTS] = {"group", "id", "mark", "title", "where", "url", "text"};
    for (size_t p = 0; p < PULL_PARTS; p++) { printf("%s\"%s\":", p ? "," : "{", names[p]); print_field(item->part[p]); }
    putchar('}');
}
static void print_groups(const struct pull_record *r) {
    const char *comma = "";
    for (size_t g = 0; pull_groups[g]; g++) {
        struct pull_tally tally = pull_count(r, pull_groups[g]);
        if (!tally.all) continue;
        printf("%s\"%s\":{\"revision\":\"%s\",\"new\":%zu,\"total\":%zu}", comma, pull_groups[g], tally.revision, tally.fresh, tally.all);
        comma = ",";
    }
}
static void print_record(const struct pull_record *r) {
    printf("{\"number\":%lld,\"state\":", number(r->number)); print_field(r->state);
    printf(",\"draft\":%s,\"commit\":", number(r->draft) ? "true" : "false"); print_field(r->commit);
    fputs(",\"review\":", stdout); if (strcmp(r->review, "-")) print_field(r->review); else fputs("null", stdout);
    fputs(",\"url\":", stdout); print_field(r->url);
    printf(",\"checks\":{\"passed\":%lld,\"failed\":%lld,\"unfinished\":%lld,\"total\":%lld},\"items\":[", number(r->checks[0]), number(r->checks[1]), number(r->checks[2]), number(r->checks[3]));
    for (size_t i = 0; i < r->count; i++) { if (i) putchar(','); print_item(&r->items[i]); }
    fputs("],\"groups\":{", stdout); print_groups(r); printf("},\"read_at\":%lld}", number(r->read_at));
}
static int status(const char *branch, const struct f_head *head) {
    struct pull_record record; bool there = pull_load(&record, head); char directory[F_PATH], failure[512] = "";
    if (!f_path(directory, sizeof(directory), head->directory, "pull-request")) f_record_copy(directory, "error", failure, sizeof(failure));
    if (by.json) {
        fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"pr\",\"data\":{\"branch\":", stdout); f_print_json(branch);
        fputs(",\"pull_request\":", stdout); if (there) print_record(&record); else fputs("null", stdout);
        fputs(",\"error\":", stdout); f_print_json_or_null(failure); fputs("}}\n", stdout);
    } else {
        if (there) print_summary(&record); else printf("No pull request is recorded for '%s'\n", branch);
        if (*failure) printf("The last read from GitHub failed: %s\n", failure);
    }
    pull_free(&record);
    return 0;
}

/* --- one group of what is new --- */

struct follow { const char *branch, *action, *group, *revision; bool all; struct f_head head; };

/* As the agent's next turn: hydra reply gives it only to an agent whose turn
 * is over, and otherwise says why it sent nothing. */
static int deliver(const char *branch, const char *text) {
    char *argv[] = {(char *)f_hydra, (char *)"reply", (char *)branch, (char *)"--kind", (char *)"turn", (char *)"--stdin", (char *)(by.json ? "--json" : NULL), NULL};
    struct f_capture cap = {0}; int result = f_run(argv, text, strlen(text), REPLY_SECONDS, &cap) ? 1 : cap.status;
    if (cap.out) fputs(cap.out, stdout);
    if (cap.err) fputs(cap.err, stderr);
    f_capture_free(&cap);
    return result;
}
static int hand_over(const struct follow *f, const struct pull_record *record) {
    size_t taken; char *text = pull_feedback(record, f->group, &taken); int result = 0;
    if (!text) { (void)f_say_no(&by, "too_long", "read it on GitHub", "the feedback is too long to send"); return 1; }
    if (!strcmp(f->action, "--feedback")) fputs(text, stdout);
    else if (!(result = deliver(f->branch, text)) && !pull_mark(record, &f->head, &(struct pull_marking){f->group, "sent", taken}))
        fputs("Warning: it was sent, but could not be marked as sent\n", stderr);
    free(text);
    return result;
}
/* What is shown, sent or marked is one reading of the record: a refresh
 * meanwhile cannot change it. */
static int act(const struct follow *f) {
    struct pull_record record; bool there = pull_load(&record, &f->head), unseen = !strcmp(f->action, "--unseen"), seen = !strcmp(f->action, "--seen"); struct pull_tally tally = {0}; int result = 1;
    if (there) tally = pull_count(&record, f->group);
    if (!there || (*f->revision && strcmp(f->revision, tally.revision)))
        (void)f_say_no(&by, "changed", "look at it again with hydra pr <branch> --status", "The feedback on '%s' is not what you looked at any more", f->branch);
    else if (!unseen && !tally.fresh) (void)f_say_no(&by, "nothing_new", "read GitHub again with hydra pr <branch> --refresh", "Nothing new in %s for '%s'", f->group, f->branch);
    else if (seen || unseen) result = !pull_mark(&record, &f->head, &(struct pull_marking){f->group, seen ? "seen" : "new", SIZE_MAX});
    else result = hand_over(f, &record);
    pull_free(&record);
    return result;
}

/* --- hydra pr BRANCH --what --- */

/* An unauthenticated gh says so itself when it is asked something. */
static bool have_gh(void) {
    char *path = agent_executable("gh", false); bool there = path;
    free(path);
    return there || f_say_no(&by, "gh_unavailable", "install it from https://cli.github.com/", "GitHub CLI (gh) is not installed");
}
static bool wrong(const char *what, const char *action) { return f_say_no(&by, "invalid_input", HELP, what, action); }
static bool read_words(struct follow *f, int argc, char **argv) {
    static const char *const actions[] = {"--status", "--refresh", "--feedback", "--send", "--seen", "--unseen", NULL};
    const struct f_option options[] = {{.name = "--group", .text = &f->group}, {.name = "--revision", .text = &f->revision}, {.name = "--all", .flag = &f->all}, {.name = NULL}}; int kept = 0;
    f_caller_json(&by, &argc, argv);
    for (int i = 0; i < argc; i++) {
        if (!f_listed(actions, argv[i])) { argv[kept++] = argv[i]; continue; }
        if (*f->action) return f_say_no(&by, "invalid_input", HELP, "%s cannot be used with %s", argv[i], f->action);
        f->action = argv[i];
    }
    argc = kept;
    if (!f_options_among(&by, options, &argc, argv)) return false;
    if (!*f->action) f->action = "--status";
    if (argc > 1) return wrong("Unexpected argument '%s'", argv[1]);
    f->branch = argc ? argv[0] : "";
    if (f->all) return (!strcmp(f->action, "--refresh") && !argc) || f_say_no(&by, "invalid_input", HELP, "--all goes with --refresh alone");
    return *f->branch || wrong("%s needs a branch", f->action);
}
static int follow(int argc, char **argv) {
    struct follow f = {.branch = "", .action = "", .group = "", .revision = ""}; bool refresh;
    if (!read_words(&f, argc, argv)) return 1;
    refresh = !strcmp(f.action, "--refresh");
    if (f.all) return !(have_gh() && pull_refresh_all(&by));
    if (!f_head_of_branch(f.branch, &f.head)) { (void)f_say_no(&by, "head_not_found", "run hydra list", "No head found for branch '%s'", f.branch); return 1; }
    if (refresh || !strcmp(f.action, "--status")) return refresh && !(have_gh() && pull_refresh(&by, f.branch)) ? 1 : status(f.branch, &f.head);
    if (f_listed(pull_groups, f.group)) return act(&f);
    (void)wrong("%s needs --group checks, review or outside", f.action);
    return 1;
}

/* --- hydra pr [BRANCH] --- */

static int offer_browser(const char *pull) {
    char *argv[] = {(char *)"gh", (char *)"pr", (char *)"view", (char *)pull, (char *)"--web", NULL};
    return isatty(STDIN_FILENO) && confirmed("Open in browser?") ? helper_run(argv) : 0;
}
static int open_for(const char *branch) {
    struct f_head head; char pull[32], *made; int result;
    if (!f_head_of_branch(branch, &head)) { (void)f_say_no(&by, "head_not_found", "run hydra list", "No session found for branch '%s'", branch); return 1; }
    f_record_copy(head.directory, "pr", pull, sizeof(pull));
    if (*pull && strcmp(pull, "-") != 0) { printf("Branch '%s' already has PR #%s\n", branch, pull); return offer_browser(pull); }
    printf("Creating PR for branch '%s'...\n", branch); (void)fflush(stdout);
    if (!(made = github_pull_create(branch, false))) return 1;
    if (!f_head_put(branch, "pr", made)) fprintf(stderr, "Warning: created PR #%s, but it could not be recorded\n", made);
    printf("Created PR #%s\n", made); (void)fflush(stdout);
    result = offer_browser(made);
    free(made);
    return result;
}
int pull_command(int argc, char **argv) {
    char *own; int result = 1;
    for (int i = 0; i < argc; i++) if (argv[i][0] == '-') return follow(argc, argv);
    if (argc > 1) { (void)wrong("Unexpected argument '%s'", argv[1]); return 1; }
    if (argc) return open_for(argv[0]);
    if ((own = f_own_branch())) result = open_for(own);
    else (void)f_say_no(&by, "invalid_input", "run hydra pr <branch>", "Not in a Hydra session and no branch specified");
    free(own);
    return result;
}
