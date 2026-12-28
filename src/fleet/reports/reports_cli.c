#include "fleet/reports/reports.h"
#include "fleet/definition/definition.h"
#include "fleet/events/events.h"
#include "fleet/messages/messages.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/waiting/waiting.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define WORD 64
#define LOWER "abcdefghijklmnopqrstuvwxyz"
#define DIGITS "0123456789"

static int fail(const char *message) { fprintf(stderr, "%s\n", message); return 1; }
/* A stop that came while a lock was held let the work end first. */
static int ended(int status) { return f_stopped ? 128 + (int)f_stopped : status; }

/* outcome BRANCH OUTCOME [--actor KIND] [--summary TEXT] */
int outcome_command(int argc, char **argv) {
    struct report_outcome report = {.actor_kind = "human", .actor = "local", .summary = "", .instance = ""};
    if (argc < 2 || !*argv[0] || !*argv[1]) return fail("Usage: hydra outcome <branch> <done|failed|blocked|abandoned|canceled> [--actor <human|agent>] [--summary <text>]");
    report.branch = argv[0]; report.outcome = argv[1];
    for (int i = 2; i < argc; i += 2) {
        const char **value = !strcmp(argv[i], "--actor") ? &report.actor_kind : !strcmp(argv[i], "--summary") ? &report.summary : NULL;
        if (!value) { fprintf(stderr, "Error: unknown outcome option '%s'\n", argv[i]); return 1; }
        if (i + 1 == argc) { fprintf(stderr, "Error: %s needs a value\n", argv[i]); return 1; }
        *value = argv[i + 1];
    }
    if (report_declared(&report) != REPORT_DONE) { fprintf(stderr, "Error: could not declare outcome '%s'\n", report.outcome); return ended(1); }
    printf("Declared %s for %s (current instance only)\n", report.outcome, report.branch);
    return 0;
}

/* The JSON of an adapter is canonical: these members in this order, with
 * nothing but space between, so it is matched and not parsed. */
struct matching { const char *at; bool failed; };
static void expect(struct matching *m, const char *text) {
    size_t length = strlen(text);
    if (m->failed || strncmp(m->at, text, length)) m->failed = true; else m->at += length;
}
static void word(struct matching *m, const char *letters, char out[WORD]) {
    size_t length = m->failed ? 0 : strspn(m->at, letters);
    *out = '\0';
    if (!length || length >= WORD) { m->failed = true; return; }
    memcpy(out, m->at, length); out[length] = '\0';
    m->at += length;
}
static bool matched(const struct matching *m) { return !m->failed && !*m->at; }
/* Standard input without its white space; false when it is over the limit. */
static bool input(char *text, size_t limit) {
    size_t length, kept = 0;
    if (f_read_fd(STDIN_FILENO, text, limit, &length)) return false;
    for (size_t i = 0; i < length; i++) if (!strchr(" \t\r\n", text[i])) text[kept++] = text[i];
    text[kept] = '\0';
    return kept == strlen(text);
}

struct ingested { char instance[WORD], kind[WORD], status[WORD]; };
static bool ingest_input(struct ingested *in) {
    char text[8193]; struct matching m = {.at = text};
    if (!input(text, sizeof(text) - 1)) { fputs("Error: adapter input exceeds 8192 bytes\n", stderr); return false; }
    expect(&m, "{\"schema_version\":1,\"instance_id\":\""); word(&m, LOWER DIGITS "_", in->instance);
    expect(&m, "\",\"kind\":\""); word(&m, LOWER, in->kind); expect(&m, "\",\"status\":\""); word(&m, LOWER "-", in->status); expect(&m, "\"}");
    if (!matched(&m)) fputs("Error: malformed adapter event; use canonical adapter JSON v1\n", stderr);
    return matched(&m);
}
static bool ingest_known(const struct ingested *in, bool observed) {
    static const char *const statuses[] = {"starting", "running", "idle", "exited", "failed", "unavailable", NULL}, *const outcomes[] = {"done", "failed", "blocked", "abandoned", "canceled", NULL};
    if (!observed && strcmp(in->kind, "outcome")) { fputs("Error: adapter kind must be observed or outcome\n", stderr); return false; }
    if (f_listed(observed ? statuses : outcomes, in->status)) return true;
    fprintf(stderr, "Error: unsupported adapter status '%s'\n", in->status);
    return false;
}
static enum report_result ingest_record(const char *branch, const struct ingested *in, bool observed) {
    if (observed) return report_observed(&(struct report_status){branch, in->status, "adapter", "reported", "", in->instance});
    return report_declared(&(struct report_outcome){branch, in->status, "adapter", "generic-ingest", "", in->instance});
}
static int ingest(int argc, char **argv) {
    struct ingested in; struct report_head found; enum report_result result; bool observed;
    if (argc != 1 || !*argv[0]) return fail("Usage: hydra adapter ingest <branch>");
    if (!ingest_input(&in) || !ingest_known(&in, observed = !strcmp(in.kind, "observed")) || !report_head_load(&found, argv[0])) return 1;
    if (strcmp(found.instance, in.instance)) return fail("Error: stale adapter event for non-current instance");
    result = ingest_record(argv[0], &in, observed);
    if (result == REPORT_DONE) { printf("Accepted adapter event for %s instance %s\n", argv[0], in.instance); return 0; }
    if (f_stopped) return ended(1);
    if (result == REPORT_BUSY) fprintf(stderr, "Error: project state lock is busy; adapter event for %s was not recorded\n", argv[0]);
    else fprintf(stderr, "Error: failed to record adapter event for %s (state or event store unavailable, or the instance changed)\n", argv[0]);
    return 1;
}

/* An observer's report is the cheap moment to bound the activity logs and to
 * summarise sessions that ended while it watched. The shell does that, and at
 * most every ten minutes; it is only started when that time is over. */
#define MAINTAIN_SECONDS 600
static void maintain_sessions(const char *project) {
    char *argv[] = {(char *)f_hydra, (char *)"adapter", (char *)"maintain-sessions", NULL}, directory[F_PATH]; struct f_capture cap = {0};
    int64_t last, now = (int64_t)time(NULL);
    if (f_format(directory, sizeof(directory), "%s/projects/%s/activity", f_state_root(), project) || f_present(directory) != F_FOUND) return;
    last = f_record_number(directory, "maintained");
    if (last && last <= now && now - last < MAINTAIN_SECONDS) return;
    if (f_run(argv, NULL, 0, 300, &cap)) fputs("Warning: session summaries were not brought up to date\n", stderr);
    f_capture_free(&cap);
}
static bool activity_input(struct report_activity *report, char instance[WORD], char state[WORD]) {
    char text[1025], since[WORD]; struct matching m = {.at = text};
    if (!input(text, sizeof(text) - 1)) { fputs("Error: activity input exceeds 1024 bytes\n", stderr); return false; }
    expect(&m, "{\"schema_version\":1,\"instance_id\":\""); word(&m, LOWER DIGITS "_", instance);
    expect(&m, "\",\"kind\":\"activity\",\"state\":\""); word(&m, LOWER, state); expect(&m, "\",\"since\":"); word(&m, DIGITS, since); expect(&m, "}");
    if (!matched(&m) || !f_valid_id(instance, "instance_") || (report->since = event_number(since, 4294967294LL)) < 1) {
        fputs("Error: malformed activity event; use canonical activity JSON v1\n", stderr);
        return false;
    }
    if (!strcmp(state, "active") || !strcmp(state, "quiet")) return true;
    fputs("Error: activity state must be active or quiet\n", stderr);
    return false;
}
static int activity(int argc, char **argv) {
    char instance[WORD], state[WORD], project[64]; struct report_activity report = {.instance = instance, .state = state}; bool changed;
    if (argc != 1 || !*argv[0]) return fail("Usage: hydra adapter activity <branch>");
    report.branch = argv[0];
    if (!activity_input(&report, instance, state)) return 1;
    if (!report_activity(&report, &changed)) { fprintf(stderr, "Error: activity for %s was not recorded\n", argv[0]); return ended(1); }
    if (changed) printf("Recorded activity for %s instance %s (%s, inferred from tmux)\n", argv[0], instance, state);
    else printf("Unchanged activity for %s instance %s (%s)\n", argv[0], instance, state);
    if (f_project_id(project)) maintain_sessions(project);
    return 0;
}
/* An observer says that it watches this project's terminals now. */
static int watch(int argc, char **argv) {
    char project[64];
    (void)argv;
    if (argc) return fail("Usage: hydra adapter watch");
    if (!f_project_id(project)) return fail("Error: no Hydra project here");
    if (!coverage_beat(project, (int64_t)time(NULL), COVERAGE_INTERVALS)) { fputs("Error: observer coverage was not recorded\n", stderr); return ended(1); }
    printf("Observer coverage recorded for %s\n", project);
    maintain_sessions(project);
    return 0;
}
/* safe-point BRANCH INSTANCE BYTES: the messages for exactly this instance. */
static int safe_point(int argc, char **argv) {
    char *all[] = {(char *)"safe-point", argc == 3 ? argv[0] : NULL, argc == 3 ? argv[1] : NULL, argc == 3 ? argv[2] : NULL, NULL};
    return argc == 3 ? messages_cli(4, all) : fail("Usage: hydra adapter safe-point <branch> <instance> <bytes>");
}
/* workflow-path NAME [--json]: the file of a workflow, if this project trusts it. */
static int workflow_path(int argc, char **argv) {
    char *all[] = {(char *)"path", argc ? argv[0] : NULL, argc > 1 ? argv[1] : NULL, NULL};
    return argc == 1 || argc == 2 ? definition_command(argc + 1, all) : fail("Usage: hydra adapter workflow-path <name> [--json]");
}
int adapter_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(int argc, char **argv); } others[] = {{"safe-point", safe_point}, {"workflow-path", workflow_path}, {"claude-hook", hook_command}, {"agent-output", agent_output_command}, {"agent-status", agent_status_command}};
    for (size_t i = 0; argc && i < sizeof(others) / sizeof(*others); i++) if (!strcmp(argv[0], others[i].name)) return others[i].run(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "ingest")) return ingest(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "activity")) return activity(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "watch")) return watch(argc - 1, argv + 1);
    return fail("Usage: hydra adapter <ingest|activity> <branch> | hydra adapter watch");
}
