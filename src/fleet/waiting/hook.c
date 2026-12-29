#include "fleet/waiting/waiting.h"
#include "fleet/phone/phone.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* One hook of Claude Code: what it was given, whether hydra reply may answer it,
 * and what came of it. */
struct hook {
    struct instance instance; struct call call; bool keep;
    char key[200]; struct waiting wait; const char *event;  /* NULL when nothing is to be told */
    char since[32], directory[F_PATH]; bool offered;
};
static bool is(const char *text, const char *wanted) { return !strcmp(text, wanted); }
static bool either(const char *text, const char *one, const char *other) { return is(text, one) || is(text, other); }

/* --- what each event does to the record --- */

static bool begin(struct hook *hook, const struct over *over, const char *kind, const char *key) {
    hook->wait = (struct waiting){.kind = kind, .key = key, .detail = is(kind, "turn") ? "-" : hook->call.detail};
    if (!record_change(&hook->instance, over, &hook->wait) || f_format(hook->since, sizeof(hook->since), "%" PRId64, hook->wait.since)) return false;
    hook->event = is(kind, "turn") ? "lifecycle.turn-ended" : "lifecycle.waiting";
    return true;
}
static bool on_request(struct hook *hook) {
    if (!begin(hook, &(struct over){.key = hook->key, .turn = true}, is(hook->call.tool, "AskUserQuestion") ? "question" : "permission", hook->key)) return false;
    /* Claude Code shows a subagent's prompt only after its hooks ended, so those
     * are left to the terminal. */
    hook->offered = hook->keep && !*hook->call.agent && request_directory(&hook->instance, hook->since, hook->key, hook->directory) && request_offer(hook->directory, &hook->call);
    return true;
}
/* An approved tool is known to be approved only when it finishes, since Claude
 * Code reports nothing earlier. */
static bool on_finished(struct hook *hook) {
    char prefix[200]; bool main_agent = !*hook->call.agent;
    if (f_copy(prefix, sizeof(prefix), hook->key)) return false;
    /* The answers are part of a finished question's input. */
    if (either(hook->call.tool, "AskUserQuestion", "ExitPlanMode")) strrchr(prefix, '/')[1] = '\0';
    return record_change(&hook->instance, &(struct over){.prefix = prefix, .turn = main_agent, .notice = main_agent}, NULL);
}
static bool waits(const struct hook *hook) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), hook->instance.directory, "waiting") && f_present(path) != F_MISSING;
}
static bool on_notification(struct hook *hook) {
    static const char *const asks[] = {"elicitation_dialog", "elicitation_url_dialog", "agent_needs_input"}; const char *type = hook->call.type, *kind = NULL;
    if (either(type, "elicitation_complete", "elicitation_response")) return record_change(&hook->instance, &(struct over){.notice = true}, NULL);
    for (size_t i = 0; i < 3; i++) if (is(type, asks[i])) kind = "question";
    /* A prompt that no PermissionRequest announced. */
    if (is(type, "permission_prompt") && !waits(hook)) kind = "permission";
    return !kind || begin(hook, &(struct over){.notice = true, .turn = true}, kind, "notice");
}
static bool on_stop(struct hook *hook) {
    bool done; const struct over turn = {.prefix = "-/", .turn = true, .notice = true}, all = {.all = true};
    /* Claude Code goes on by itself when a background task ends. With none left
     * no subagent runs either, so nothing can still be open: a permission refused
     * in the terminal had no hook that said so. */
    done = hook->call.tasks ? record_change(&hook->instance, &turn, NULL) : begin(hook, &all, "turn", "turn");
    if (hook->keep) request_turn(&hook->instance, &hook->call);
    return done;
}
/* Stopped by hand, so nobody needs to be told; the prompt is empty again. */
static bool on_interrupt(struct hook *hook) {
    bool done;
    done = begin(hook, &(struct over){.all = true}, "turn", "turn");
    hook->event = NULL;
    return done;
}
static bool on_prompt(struct hook *hook) {
    char said[F_PATH];
    if (request_directory(&hook->instance, "", "turn", said) && f_present(said) == F_FOUND && f_remove_tree(said)) fprintf(stderr, "Warning: %s could not be removed\n", said);
    return record_change(&hook->instance, &(struct over){.all = true}, NULL);
}
static const struct { const char *name; bool (*run)(struct hook *hook); bool counts; } events[] = {
    {"PermissionRequest", on_request, false}, {"PostToolUse", on_finished, false}, {"PostToolUseFailure", on_finished, false}, {"Notification", on_notification, false},
    {"Stop", on_stop, true}, {"Interrupt", on_interrupt, true}, {"UserPromptSubmit", on_prompt, false}, {"SessionEnd", on_prompt, true}};

/* --- the command --- */

static bool tell(const struct hook *hook) {
    char payload[256] = "{}", tool[96] = "null";
    if (!hook->event) return true;
    if (*hook->call.tool && f_format(tool, sizeof(tool), "\"%s\"", hook->call.tool)) return false;
    if (is(hook->event, "lifecycle.waiting") && f_format(payload, sizeof(payload), "{\"kind\":\"%s\",\"tool\":%s}", hook->wait.kind, tool)) return false;
    phone_wait(&hook->instance, &hook->wait);
    instance_event(&hook->instance, hook->event, "claude", payload);
    return true;
}
static bool record(struct hook *hook) {
    bool done = true, counts = false;
    /* The key is <agent>/<tool>/<input>. */
    if (f_format(hook->key, sizeof(hook->key), "%s/%s/%s", *hook->call.agent ? hook->call.agent : "-", hook->call.tool, hook->call.digest)) return false;
    if (!instance_lock(&hook->instance, "record agent wait")) return false;
    for (size_t i = 0; i < sizeof(events) / sizeof(*events); i++) if (is(hook->call.event, events[i].name)) { done = events[i].run(hook); counts = events[i].counts; }
    instance_unlock(&hook->instance);
    if (done && counts) usage_record(&hook->instance, "claude", hook->call.transcript);
    return done && tell(hook);
}
static int run(struct hook *hook) {
    if (!f_record_is(hook->instance.head.directory, "current-instance", hook->instance.id) || f_present(hook->instance.directory) != F_FOUND) {
        fputs("Error: stale hook for non-current instance\n", stderr);
        return 1;
    }
    if (!record(hook)) return 1;
    if (hook->offered) request_await(&hook->instance, hook->directory, hook->since, hook->key);
    return 0;
}
int hook_command(int argc, char **argv) {
    static struct hook hook; int status;
    if ((argc != 3 && (argc != 4 || !is(argv[3], "request"))) || !instance_of(&hook.instance, argv[0], argv[1], argv[2])) {
        fputs("Usage: hydra adapter claude-hook <project-id> <head-id> <instance-id> [request]\n", stderr);
        return 1;
    }
    hook.keep = argc == 4;
    if (!call_read(&hook.call, STDIN_FILENO)) { call_free(&hook.call); return 1; }
    status = run(&hook);
    call_free(&hook.call);
    return status;
}
