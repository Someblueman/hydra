#include "fleet/admission/admission.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <inttypes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WEEK 604800
#define PAUSE_MS 200
#define NOT_ADMITTED 125

/* A command that is no admission command itself reads and prints no JSON. */
static enum { IN_JSON, IN_WORDS, SILENT } voice;
static int refuse(const char *code, const char *message) { return voice == SILENT ? 1 : f_refuse(voice == IN_JSON, "admission", code, message, "inspect hydra admission status --json"); }
static int failed(void) { return refuse("write_failed", "The admission record could not be saved"); }
static void print_request(const struct admission *a, const struct admission_request *r) {
    int64_t age = a->now - r->requested;
    printf("{\"id\":\"%s\",\"project\":\"%s\",\"state\":\"%s\",\"requested_at\":%" PRId64 ",\"deadline\":%" PRId64 ",\"sequence\":%" PRId64 ",\"required_labels\":\"%s\",\"reason\":\"%s\",\"age_seconds\":%" PRId64 "}",
        r->id, r->project, admission_state_names[r->state], r->requested, r->deadline, r->sequence, r->labels, r->reason, age > 0 ? age : 0);
}
static int answer(const struct admission *a, const struct admission_request *r) {
    if (voice != IN_JSON) return 0;
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"admission\",\"data\":", stdout);
    print_request(a, r); puts("}");
    return 0;
}

static int configure(struct admission *a, int argc, char **argv) {
    struct admission_policy p;
    if (argc != 5) return refuse("invalid_input", "Expected host limit, project limit, disk floor KiB, queue limit, and comma-separated labels");
    p = (struct admission_policy){admission_number(argv[0]), admission_number(argv[1]), admission_number(argv[2]), admission_number(argv[3]), ""};
    if (p.host_limit < 0 || p.project_limit < 0 || p.disk_floor_kb < 0 || p.queue_limit < 0 || !admission_labels(argv[4]) || f_copy(p.labels, sizeof(p.labels), argv[4]))
        return refuse("invalid_input", "Expected host limit, project limit, disk floor KiB, queue limit, and comma-separated labels");
    if (!admission_configure(a, &p)) return failed();
    puts("{\"schema_version\":1,\"ok\":true,\"command\":\"admission\",\"data\":{\"configured\":true}}");
    return 0;
}
static int status(struct admission *a, int argc, char **argv) {
    const struct admission_policy *p = &a->policy; bool summary = argc && !strcmp(argv[0], "--summary"), comma = false;
    if (argc > 1 || (argc && !summary && strcmp(argv[0], "--json"))) return refuse("invalid_input", "status takes --json or --summary");
    if (!admission_scan(a, NULL)) return refuse("recovery_required", "Invalid admission record");
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"admission\",\"data\":{\"observed_at\":%" PRId64 ",\"observation_age_seconds\":0,\"host_limit\":%" PRId64 ",\"project_limit\":%" PRId64 ",\"disk_floor_kb\":%" PRId64
        ",\"disk_free_kb\":%" PRId64 ",\"queue_limit\":%" PRId64 ",\"labels\":\"%s\",\"reserved\":%" PRId64 ",\"queued\":%" PRId64 ",\"requests\":[",
        a->now, p->host_limit, p->project_limit, p->disk_floor_kb, a->disk_free_kb, p->queue_limit, p->labels, a->reserved, a->queued);
    for (size_t i = 0; !summary && i < a->count; i++) {
        if (!*a->requests[i].id) continue;
        if (comma) putchar(',');
        print_request(a, &a->requests[i]); comma = true;
    }
    printf("],\"requests_omitted\":%s}}\n", summary ? "true" : "false");
    return 0;
}

/* A request that exists is asked for again by the same words, and only by
 * those: the caller may have lost the first answer. */
static bool same(const struct admission_request *r, char **argv) {
    return !strcmp(r->project, argv[0]) && !strcmp(r->labels, argv[2]) && r->deadline - r->requested == admission_number(argv[1]);
}
static bool make(struct admission *a, struct admission_request *r, const char *id, char **argv) {
    *r = (struct admission_request){.state = ADMISSION_QUEUED, .requested = a->now, .deadline = a->now + admission_number(argv[1]), .sequence = a->next};
    if (f_copy(r->id, sizeof(r->id), id) || f_copy(r->project, sizeof(r->project), argv[0])) return false;
    if (f_copy(r->labels, sizeof(r->labels), argv[2]) || f_copy(r->reason, sizeof(r->reason), "pending") || !admission_write(a, r)) return false;
    if (!a->first) a->first = r->sequence;
    return true;
}
/* ID PROJECT SECONDS LABELS, into request. */
static int ask(struct admission *a, const char *id, int argc, char **argv, struct admission_request *request) {
    struct admission_request *known; int64_t seconds = argc == 3 ? admission_number(argv[1]) : -1;
    if (argc != 3 || !admission_token(argv[0]) || seconds < 1 || seconds > WEEK || !admission_labels(argv[2]))
        return refuse("invalid_input", "Expected project ID, queue seconds (1..604800), and labels");
    if (!admission_scan(a, id)) return refuse("recovery_required", "Invalid admission record");
    if ((known = admission_find(a, id))) {
        if (!same(known, argv)) return refuse("submission_conflict", "Request ID already binds different or invalid inputs");
        *request = *known;
    } else if (a->queued >= a->policy.queue_limit) return refuse("queue_full", "Host admission queue is full");
    else if (!make(a, request, id, argv)) return failed();
    return admission_claim(a, request) ? 0 : failed();
}

/* What a command does with a request that exists. */
static int inspect(struct admission *a, struct admission_request *r) { (void)a; (void)r; return 0; }
static int claim(struct admission *a, struct admission_request *r) { return admission_claim(a, r) ? 0 : failed(); }
static int become(struct admission *a, struct admission_request *r, enum admission_state state, const char *reason) {
    r->state = state;
    return !f_copy(r->reason, sizeof(r->reason), reason) && admission_write(a, r) ? 0 : failed();
}
static int cancel(struct admission *a, struct admission_request *r) {
    if (r->state == ADMISSION_QUEUED) return become(a, r, ADMISSION_CANCELLED, "cancelled");
    if (r->state == ADMISSION_RESERVED || r->state == ADMISSION_UNKNOWN) return refuse("execution_owned", "Cancel the execution owner; its reservation remains held");
    return 0;
}
static int unknown(struct admission *a, struct admission_request *r) {
    if (r->state != ADMISSION_RESERVED && r->state != ADMISSION_UNKNOWN) return refuse("invalid_state", "Only an execution reservation can have an unknown outcome");
    return become(a, r, ADMISSION_UNKNOWN, "outcome_unknown");
}
static int release(struct admission *a, struct admission_request *r) {
    if (r->state != ADMISSION_RESERVED && r->state != ADMISSION_UNKNOWN && r->state != ADMISSION_RELEASED) return refuse("invalid_state", "Only an execution reservation may be released");
    return become(a, r, ADMISSION_RELEASED, "termination_confirmed");
}
static const struct action { const char *name; int (*run)(struct admission *a, struct admission_request *r); } actions[] = {
    {"inspect", inspect}, {"claim", claim}, {"cancel", cancel}, {"unknown", unknown}, {"release", release}};

static int run_action(struct admission *a, const struct action *action, const char *id, struct admission_request **found) {
    struct admission_request r;
    if (!admission_read(a, id, &r)) return refuse("not_found", "Admission request unavailable");
    if (!admission_scan(a, id) || !(*found = admission_find(a, id))) return refuse("recovery_required", "Invalid admission record");
    return action->run(a, *found);
}
static int act(struct admission *a, const struct action *action, const char *id) {
    struct admission_request *found; int result = run_action(a, action, id, &found);
    return result ? result : answer(a, found);
}
static int on_request(struct admission *a, int argc, char **argv) {
    struct admission_request r = {.id = ""}; size_t at = 0; int result; bool ask_for = !strcmp(argv[0], "request");
    while (at < sizeof(actions) / sizeof(actions[0]) && strcmp(argv[0], actions[at].name)) at++;
    if (!ask_for && at == sizeof(actions) / sizeof(actions[0])) return refuse("invalid_input", "Unknown admission action");
    if (argc < 2 || !admission_token(argv[1])) return refuse("invalid_input", "A restricted request ID is required");
    if (ask_for) return (result = ask(a, argv[1], argc - 2, argv + 2, &r)) ? result : answer(a, &r);
    if (actions[at].run == release) {
        if (argc != 3 || strcmp(argv[2], "--confirmed")) return refuse("confirmation_required", "Release requires confirmed execution termination");
    } else if (argc != 2) return refuse("invalid_input", "Unexpected arguments");
    return act(a, &actions[at], argv[1]);
}

static int unavailable(const char *problem) {
    struct hydra_text text = {0}; char *message; int result;
    hydra_text_format(&text, "Admission storage, policy, or lock is unavailable (%s); inspect before retrying", problem);
    message = hydra_text_take(&text);
    result = refuse("state_unavailable", message ? message : problem);
    free(message);
    return result;
}
/* Runs one step under the lock. */
static int locked(int (*step)(struct admission *a, int argc, char **argv), int argc, char **argv) {
    struct admission a; const char *problem; int result = admission_open(&a, &problem) ? step(&a, argc, argv) : unavailable(problem);
    admission_close(&a);
    return result;
}

static int give_back(struct admission *a, int argc, char **argv) {
    static const struct action ended = {"release", release}; struct admission_request *found;
    (void)argc;
    return run_action(a, &ended, argv[0], &found);
}
bool admission_give_back(const char *id, bool quietly) {
    char *argv[] = {(char *)id};
    voice = quietly ? SILENT : IN_WORDS;
    return admission_token(id) && !locked(give_back, 1, argv);
}
static int lose(struct admission *a, int argc, char **argv) {
    static const struct action lost = {"unknown", unknown}; struct admission_request *found;
    (void)argc;
    return run_action(a, &lost, argv[0], &found);
}
bool admission_lose(const char *id) {
    char *argv[] = {(char *)id};
    voice = SILENT;
    return admission_token(id) && !locked(lose, 1, argv);
}

/* wait ID PROJECT SECONDS LABELS: asks and stays until the place is given. The
 * answer is the granted request, or why there is none. A wait that is stopped
 * gives its request back: nothing was started. */
static struct admission_request waiting;
static int wait_ask(struct admission *a, int argc, char **argv) {
    int result = argc < 1 || !admission_token(argv[0]) ? refuse("invalid_input", "A restricted request ID is required") : ask(a, argv[0], argc - 1, argv + 1, &waiting);
    return result || waiting.state == ADMISSION_QUEUED ? result : answer(a, &waiting);
}
static int wait_claim(struct admission *a, int argc, char **argv) {
    struct admission_request *found;
    (void)argc;
    if (!admission_scan(a, argv[0]) || !(found = admission_find(a, argv[0]))) return refuse("recovery_required", "Invalid admission record");
    if (!admission_claim(a, found)) return failed();
    waiting = *found;
    return waiting.state == ADMISSION_QUEUED ? 0 : answer(a, found);
}
static int wait_give_back(struct admission *a, int argc, char **argv) {
    struct admission_request r;
    (void)argc;
    if (!admission_read(a, argv[0], &r)) return 1;
    return r.state == ADMISSION_QUEUED ? cancel(a, &r) : r.state == ADMISSION_RESERVED ? release(a, &r) : 0;
}
static int wait_for_place(int argc, char **argv) {
    pid_t owner = getppid(); int result;
    if (locked(wait_ask, argc, argv)) return NOT_ADMITTED;
    while (waiting.state == ADMISSION_QUEUED && !f_stopped && getppid() == owner) {
        f_pause(PAUSE_MS);
        if (!f_stopped && locked(wait_claim, argc, argv)) return NOT_ADMITTED;
    }
    if (!f_stopped && getppid() == owner) return waiting.state == ADMISSION_RESERVED ? 0 : NOT_ADMITTED;
    result = f_stopped ? 128 + f_stopped : NOT_ADMITTED;
    /* A second signal must not keep the request from being given back, and a
     * process that is stopping gets no lock. */
    (void)signal(SIGINT, SIG_IGN); (void)signal(SIGTERM, SIG_IGN); (void)signal(SIGHUP, SIG_IGN);
    f_stopped = 0;
    (void)locked(wait_give_back, argc, argv);
    return result;
}
/* Why there is no place, when nothing said it yet. */
static void explain(void) {
    struct hydra_text text = {0}; char *message;
    if (waiting.state != ADMISSION_REFUSED && waiting.state != ADMISSION_EXPIRED && waiting.state != ADMISSION_CANCELLED) return;
    hydra_text_format(&text, "this computer has no place for another agent now (%s, %s)", admission_state_names[waiting.state], waiting.reason);
    message = hydra_text_take(&text);
    if (message) (void)refuse("not_admitted", message);
    free(message);
}
int admission_take(const char *id, const char *project, const char *seconds, const char *labels) {
    char *argv[] = {(char *)id, (char *)project, (char *)seconds, (char *)labels}; int result;
    waiting = (struct admission_request){.state = ADMISSION_QUEUED};
    voice = IN_WORDS;
    if ((result = wait_for_place(4, argv)) == NOT_ADMITTED) explain();
    return result;
}

int admission_command(int argc, char **argv) {
    static char *none[] = {(char *)"status", NULL};
    if (!argc) { argc = 1; argv = none; }
    if (!strcmp(argv[0], "--help")) {
        puts("hydra admission status [--json|--summary]\n"
            "hydra admission configure <host-limit> <project-limit> <disk-floor-kb> <queue-limit> <labels|->\n"
            "hydra admission request <id> <project-id> <queue-seconds> <labels|->\n"
            "hydra admission <inspect|claim|cancel|unknown> <id>\n"
            "hydra admission release <id> --confirmed");
        return 0;
    }
    if (!strcmp(argv[0], "wait")) return wait_for_place(argc - 1, argv + 1);
    if (!strcmp(argv[0], "configure")) return locked(configure, argc - 1, argv + 1);
    if (!strcmp(argv[0], "status")) return locked(status, argc - 1, argv + 1);
    return locked(on_request, argc, argv);
}
