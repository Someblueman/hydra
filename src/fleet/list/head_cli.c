#include "fleet/list/list.h"
#include "fleet/support/answer.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra lifecycle and hydra wait: one head. */
static bool is_json(const char *word) { return !strcmp(word, "--json"); }
static bool json_asked(int argc, char **argv) {
    for (int i = 0; i < argc; i++) if (is_json(argv[i])) return true;
    return false;
}
static int refuse_input(bool json, const char *command, const char *message) {
    char recovery[64];
    if (f_format(recovery, sizeof(recovery), "run hydra %s <head> --json", command)) return 1;
    return f_refuse(json, command, "invalid_input", message, recovery);
}
static int no_head(bool json, const char *command, const char *branch) {
    struct hydra_text text = {0}; char *message;
    hydra_text_format(&text, "Head '%s' is unavailable", branch);
    message = hydra_text_take(&text);
    (void)f_refuse(json, command, "not_found", message ? message : "the head is unavailable", "inspect with hydra list");
    free(message);
    return 1;
}

struct head_facts { struct f_head head; struct f_lifecycle state; char *mode, *policy; };
static bool facts_load(struct head_facts *facts, const char *branch) {
    struct f_sessions sessions = {0}; bool known;
    *facts = (struct head_facts){.mode = NULL};
    if (!f_head_of_branch(branch, &facts->head)) return false;
    facts->mode = f_head_field(&facts->head, "terminal-mode"); facts->policy = f_head_field(&facts->head, "completion-policy");
    if (facts->mode && strcmp(facts->mode, "headless")) f_sessions_load(&sessions, facts->head.project);
    known = f_lifecycle_load(&facts->state, &facts->head, &sessions) && *facts->state.instance && facts->mode && facts->policy;
    f_sessions_free(&sessions);
    return known;
}
static void facts_free(struct head_facts *facts) { f_lifecycle_free(&facts->state); free(facts->mode); free(facts->policy); }
static const char *mode_of(const struct head_facts *facts) { return strcmp(facts->mode, "headless") ? "interactive" : "headless"; }
static const char *policy_of(const struct head_facts *facts) { return *facts->policy ? facts->policy : "declared-done"; }
static const char *or_word(const char *value, const char *otherwise) { return *value ? value : otherwise; }

static void print_json(const char *branch, const struct head_facts *facts) {
    const struct f_lifecycle *state = &facts->state;
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"lifecycle\",\"data\":{\"project_id\":\"%s\",\"head_id\":\"%s\",\"instance_id\":\"%s\",\"branch\":",
        facts->head.project, facts->head.id, state->instance);
    f_print_json(branch); printf(",\"terminal_mode\":\"%s\",\"declared_outcome\":", mode_of(facts)); f_print_json_or_null(state->outcome);
    fputs(",\"observed_status\":", stdout); f_print_json_or_null(state->observed);
    fputs(",\"observed_confidence\":", stdout); f_print_json_or_null(state->confidence);
    printf(",\"liveness\":\"%s\",\"waiting\":", state->liveness); list_print_waiting(state);
    fputs(",\"completion_policy\":", stdout); f_print_json(policy_of(facts)); printf(",\"complete\":%s}}\n", state->complete ? "true" : "false");
}
static void print_wait(const struct f_waiting *waiting) {
    const char *what = "finished its turn"; char *since;
    if (!*waiting->kind) return;
    if (!strcmp(waiting->kind, "permission")) what = "needs your permission";
    if (!strcmp(waiting->kind, "question")) what = "has a question for you";
    since = list_duration((long long)time(NULL) - strtoll(waiting->since, NULL, 10));
    printf("  waiting for you: %s, since %s", what, since ? since : "-");
    if (*waiting->detail) printf(" (%s)", waiting->detail);
    putchar('\n');
    free(since);
}
static void print_text(const char *branch, const struct head_facts *facts) {
    const struct f_lifecycle *state = &facts->state;
    printf("Lifecycle for %s\n  project: %s\n  head: %s\n  instance: %s\n  terminal mode: %s\n", branch, facts->head.project, facts->head.id, state->instance, mode_of(facts));
    printf("  declared outcome: %s\n  observed status: %s (%s)\n  liveness: %s\n", or_word(state->outcome, "none"), or_word(state->observed, "unavailable"),
        or_word(state->confidence, "unavailable"), state->liveness);
    print_wait(&state->waiting);
    printf("  completion policy: %s\n  completion satisfied: %s\n", policy_of(facts), state->complete ? "true" : "false");
}
/* lifecycle BRANCH [--json] */
int lifecycle_command(int argc, char **argv) {
    struct head_facts facts; bool json = json_asked(argc, argv); int status = 0;
    if (argc < 1 || !*argv[0] || is_json(argv[0])) return refuse_input(json, "lifecycle", "head is required");
    if (argc > 2 || (argc == 2 && !is_json(argv[1]))) return refuse_input(json, "lifecycle", "unexpected arguments");
    if (!facts_load(&facts, argv[0])) status = no_head(json, "lifecycle", argv[0]);
    else if (json) print_json(argv[0], &facts);
    else print_text(argv[0], &facts);
    facts_free(&facts);
    return status;
}

/* What wait answers, beside 0 for a condition that holds. */
enum { WAIT_REFUSED = 1, WAIT_TIMEOUT = 2, WAIT_REPLACED = 3 };
struct waiting_for { const char *branch, *condition; long long seconds; bool json; };
/* A record is cheap to read again; tmux is a process each time. */
#define RECORD_PAUSE_MS 200
#define TMUX_PAUSE_MS 1000

/* The options after the branch: those that take a value, and --json. */
static int wait_values(struct waiting_for *wait, const char **seconds, int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        bool condition = !strcmp(argv[i], "--for");
        if (is_json(argv[i])) continue;
        if (!condition && strcmp(argv[i], "--timeout")) return f_refuse_argument(wait->json, "wait", argv[i], "run hydra wait <head> --json");
        if (++i == argc) return refuse_input(wait->json, "wait", condition ? "--for requires a condition" : "--timeout requires seconds");
        *(condition ? &wait->condition : seconds) = argv[i];
    }
    return 0;
}
static int wait_options(struct waiting_for *wait, int argc, char **argv) {
    const char *seconds = "300"; int status;
    wait->json = json_asked(argc, argv);
    if (argc < 1 || !*argv[0] || is_json(argv[0])) return refuse_input(wait->json, "wait", "head is required");
    wait->branch = argv[0];
    if ((status = wait_values(wait, &seconds, argc, argv))) return status;
    if (!*seconds || strspn(seconds, "0123456789") != strlen(seconds))
        return f_refuse(wait->json, "wait", "invalid_input", "timeout must be a non-negative integer", "pass --timeout <seconds>");
    wait->seconds = strtoll(seconds, NULL, 10);
    if (!f_lifecycle_condition(wait->condition))
        return f_refuse(wait->json, "wait", "invalid_input", "the condition is not known", "use complete, outcome=<outcome>, observed=<status> or liveness=<state>");
    return 0;
}
static int satisfied(const struct waiting_for *wait, const char *instance, long started) {
    if (!wait->json) { printf("Satisfied: %s %s (instance %s)\n", wait->branch, wait->condition, instance); return 0; }
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"wait\",\"data\":{\"branch\":", stdout); f_print_json(wait->branch);
    printf(",\"instance_id\":\"%s\",\"condition\":", instance); f_print_json(wait->condition);
    printf(",\"elapsed_seconds\":%ld}}\n", (f_milliseconds() - started) / 1000);
    return 0;
}
static int gave_up(const struct waiting_for *wait, const char *code, char *message, int status) {
    struct hydra_text recovery = {0}; char *next;
    hydra_text_format(&recovery, "inspect with hydra lifecycle %s", wait->branch);
    next = hydra_text_take(&recovery);
    (void)f_refuse(wait->json, "wait", code, message ? message : code, next ? next : "inspect with hydra lifecycle");
    free(message); free(next);
    return status;
}
static int replaced(const struct waiting_for *wait) { return gave_up(wait, "instance_changed", strdup("Current instance changed while waiting"), WAIT_REPLACED); }
static int timed_out(const struct waiting_for *wait) {
    struct hydra_text text = {0};
    hydra_text_format(&text, "Timed out waiting for %s", wait->condition);
    return gave_up(wait, "timeout", hydra_text_take(&text), WAIT_TIMEOUT);
}
enum seen { SEEN_NOTHING, SEEN_MET, SEEN_GONE, SEEN_REPLACED };
static enum seen look(const struct waiting_for *wait, const struct f_head *head, const char *instance, bool tmux) {
    struct f_sessions sessions = {0}; struct f_lifecycle state; enum seen seen = SEEN_NOTHING;
    if (tmux) f_sessions_load(&sessions, head->project);
    if (!f_lifecycle_load(&state, head, &sessions) || !*state.instance) seen = SEEN_GONE;
    else if (strcmp(state.instance, instance)) seen = SEEN_REPLACED;
    else if (f_lifecycle_meets(&state, wait->condition)) seen = SEEN_MET;
    f_lifecycle_free(&state); f_sessions_free(&sessions);
    return seen;
}
/* Waits for the instance that is current now: a later one is another story. */
static int wait_for(const struct waiting_for *wait, const struct f_head *head, const char *instance) {
    bool tmux = !strncmp(wait->condition, "liveness=", 9); long started = f_milliseconds();
    while (!f_stopped) {
        switch (look(wait, head, instance, tmux)) {
        case SEEN_GONE: return no_head(wait->json, "wait", wait->branch);
        case SEEN_REPLACED: return replaced(wait);
        case SEEN_MET: return satisfied(wait, instance, started);
        case SEEN_NOTHING: break;
        }
        if ((f_milliseconds() - started) / 1000 >= wait->seconds) return timed_out(wait);
        f_pause(tmux ? TMUX_PAUSE_MS : RECORD_PAUSE_MS);
    }
    return 128 + f_stopped;
}
/* wait BRANCH [--for CONDITION] [--timeout SECONDS] [--json] */
int wait_command(int argc, char **argv) {
    struct waiting_for wait = {.condition = "complete"}; struct f_head head; char *instance; int status = wait_options(&wait, argc, argv);
    if (status) return status;
    if (!f_head_of_branch(wait.branch, &head)) return no_head(wait.json, "wait", wait.branch);
    instance = f_head_field(&head, "current-instance");
    status = instance ? wait_for(&wait, &head, instance) : WAIT_REFUSED;
    free(instance);
    return status;
}
