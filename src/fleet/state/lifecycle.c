#include "fleet/state/lifecycle.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* src/tui/store_heads.c reads the same records. */
static bool is(const char *value, const char *wanted) { return value && !strcmp(value, wanted); }

static bool has_bytes(const struct f_head *instance, const char *name) {
    char path[F_PATH]; struct stat info;
    return !f_path(path, sizeof(path), instance->directory, name) && !stat(path, &info) && info.st_size > 0;
}
static bool has_file(const struct f_head *instance, const char *name) {
    char path[F_PATH]; struct stat info;
    return !f_path(path, sizeof(path), instance->directory, name) && !stat(path, &info) && S_ISREG(info.st_mode);
}
static bool decimal(const char *text) { return *text && strspn(text, "0123456789") == strlen(text); }

/* A head without a terminal is seen through its process, never through tmux. */
static const char *worker_liveness(const struct f_head *instance, const char *observed) {
    char *pid; bool alive;
    if (is(observed, "idle") || is(observed, "unavailable")) return "unavailable";
    if (!is(observed, "starting") && !is(observed, "running")) return "stopped";
    pid = f_head_field(instance, "pid"); alive = pid && decimal(pid) && !f_process_ended(pid);
    free(pid);
    return alive ? "live" : "unavailable";
}
static const char *liveness(const struct f_head *head, const struct f_head *instance, const char *observed, const struct f_sessions *sessions) {
    char *session = f_head_field(instance, "session"), *mode = f_head_field(head, "terminal-mode"); const char *found;
    if (is(mode, "headless") || is(session, "-")) found = worker_liveness(instance, observed);
    else found = session && f_sessions_has(sessions, session) ? "live" : "stopped";
    free(session); free(mode);
    return found;
}

static const char *waiting_reply(const struct f_head *instance, const struct f_waiting *waiting) {
    const char *key = strrchr(waiting->key, '/'); char name[512], *listener; bool listens;
    if (is(waiting->kind, "turn")) return is(waiting->key, "turn") ? "prompt" : "terminal";
    if (f_format(name, sizeof(name), "requests/%s-%s/listener", waiting->since, key ? key + 1 : waiting->key)) return "terminal";
    listener = f_head_field(instance, name);
    listens = listener && decimal(listener) && *listener != '0' && !kill((pid_t)strtol(listener, NULL, 10), 0);
    free(listener);
    if (!listens) return "terminal";
    return is(waiting->kind, "question") ? "answers" : "decision";
}
static char *next_field(char **rest) {
    char *field = *rest + strspn(*rest, "\t"), *end = field + strcspn(field, "\t");
    *rest = *end ? end + 1 : end; *end = '\0';
    return field;
}
static void waiting_clear(struct f_waiting *waiting) {
    free(waiting->since); free(waiting->key); free(waiting->detail);
    *waiting = (struct f_waiting){.kind = "", .reply = "terminal"};
}
/* Takes one line, SINCE KIND KEY DETAIL with tabs between. True when it is a
 * wait. */
static bool waiting_line(struct f_waiting *waiting, char *line) {
    static const char *const kinds[] = {"permission", "question", "turn"}; const char *known = NULL;
    char *since = next_field(&line), *kind = next_field(&line), *key = next_field(&line);
    for (size_t i = 0; i < 3; i++) if (!strcmp(kind, kinds[i])) known = kinds[i];
    if (!known || !decimal(since) || *since == '0' || strlen(since) > 10) return false;
    line += strspn(line, "\t");
    waiting_clear(waiting);
    waiting->kind = known; waiting->since = strdup(since); waiting->key = strdup(key); waiting->detail = strdup(strcmp(line, "-") ? line : "");
    return true;
}
/* The lines of the record; NULL when nothing waits. */
static char *waiting_text(const struct f_head *instance) {
    char path[F_PATH];
    return has_file(instance, "agent-exit") || f_path(path, sizeof(path), instance->directory, "waiting") ? NULL : f_read(path, F_LIMIT);
}
/* The oldest question comes before a finished turn, and a finished turn is no
 * wait once an outcome was declared. A line still being written is left out. */
static void waiting_load(struct f_waiting *waiting, const struct f_head *instance) {
    char *text = waiting_text(instance), *line, *end; struct f_waiting seen = {.kind = ""};
    bool declared = has_bytes(instance, "declared-outcome");
    if (!text) return;
    for (line = text; (end = strchr(line, '\n')); line = end + 1) {
        *end = '\0';
        if (!waiting_line(&seen, line) || (is(seen.kind, "turn") && (*waiting->kind || declared))) continue;
        waiting_clear(waiting);
        *waiting = seen; seen = (struct f_waiting){.kind = ""};
        if (!is(waiting->kind, "turn")) break;
    }
    waiting_clear(&seen);
    free(text);
}

static bool complete(const struct f_head *head, const struct f_head *instance, const struct f_lifecycle *state) {
    char *policy = f_head_field(head, "completion-policy"), *code = f_head_field(instance, "observed-exit-code");
    bool declared = is(state->outcome, "done"), exited = is(state->observed, "exited") && is(code, "0"), met = false;
    if (is(policy, "") || is(policy, "declared") || is(policy, "declared-done")) met = declared;
    else if (is(policy, "observed-exit-zero")) met = exited;
    else if (is(policy, "either")) met = declared || exited;
    free(policy); free(code);
    return met;
}
static bool current_instance(const struct f_head *head, struct f_head *instance, char *id) {
    char name[96]; struct stat info;
    *instance = *head;
    return f_valid_id(id, "instance_") && !f_format(name, sizeof(name), "instances/%s", id) &&
        !f_path(instance->directory, sizeof(instance->directory), head->directory, name) && !stat(instance->directory, &info) && S_ISDIR(info.st_mode);
}
bool f_lifecycle_load(struct f_lifecycle *state, const struct f_head *head, const struct f_sessions *sessions) {
    struct f_head instance; char *id = head ? f_head_field(head, "current-instance") : NULL;
    *state = (struct f_lifecycle){.liveness = "unavailable", .waiting = {.kind = "", .reply = "terminal"}};
    if (!head || !id || !current_instance(head, &instance, id)) {
        free(id);
        state->instance = strdup(""); state->outcome = strdup("");
        state->observed = strdup("unavailable"); state->confidence = strdup("unavailable");
        return state->instance && state->outcome && state->observed && state->confidence;
    }
    state->instance = id;
    state->outcome = f_head_field(&instance, "declared-outcome");
    state->observed = f_head_field(&instance, "observed-status");
    state->confidence = f_head_field(&instance, "observed-confidence");
    if (!state->outcome || !state->observed || !state->confidence) return false;
    state->liveness = liveness(head, &instance, state->observed, sessions);
    state->complete = complete(head, &instance, state);
    if (!is(state->liveness, "live")) return true;
    waiting_load(&state->waiting, &instance);
    if (!*state->waiting.kind) return true;
    if (!state->waiting.since || !state->waiting.key || !state->waiting.detail) return false;
    state->waiting.reply = waiting_reply(&instance, &state->waiting);
    return true;
}
bool f_lifecycle_wait(struct f_lifecycle *state, const struct f_head *head, const char *since, const char *key) {
    struct f_head instance; struct f_waiting seen = {.kind = ""}; char *text, *line, *end; bool found = false;
    if (!is(state->liveness, "live") || !current_instance(head, &instance, state->instance) || !(text = waiting_text(&instance))) return false;
    for (line = text; !found && (end = strchr(line, '\n')); line = end + 1) {
        *end = '\0';
        found = waiting_line(&seen, line) && is(seen.since, since) && is(seen.key, key) && seen.detail;
    }
    free(text);
    if (!found) { waiting_clear(&seen); return false; }
    waiting_clear(&state->waiting);
    state->waiting = seen; state->waiting.reply = waiting_reply(&instance, &state->waiting);
    return true;
}
void f_lifecycle_free(struct f_lifecycle *state) {
    free(state->instance); free(state->outcome); free(state->observed); free(state->confidence);
    waiting_clear(&state->waiting);
    *state = (struct f_lifecycle){0};
}
bool f_lifecycle_meets(const struct f_lifecycle *state, const char *condition) {
    static const char *const outcomes[] = {"done", "failed", "blocked", "abandoned", "canceled", NULL};
    if (!*state->instance) return false;
    if (is(condition, "complete")) return state->complete;
    if (is(condition, "outcome=terminal")) return f_listed(outcomes, state->outcome);
    if (!strncmp(condition, "outcome=", 8)) return is(state->outcome, condition + 8);
    if (!strncmp(condition, "observed=", 9)) return is(state->observed, condition + 9);
    if (!strncmp(condition, "liveness=", 9)) return is(state->liveness, condition + 9);
    return false;
}
bool f_lifecycle_condition(const char *condition) {
    static const char *const prefixes[] = {"outcome=", "observed=", "liveness="};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (!strncmp(condition, prefixes[i], strlen(prefixes[i]))) return condition[strlen(prefixes[i])] != '\0';
    return is(condition, "complete");
}
