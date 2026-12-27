#include "fleet/wake/wake.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DAY 86400

/* The first error a command reported, or its last words. */
static void said(struct f_capture *cap, const char *fallback, struct wake_error *error, const char *code, const char *next) {
    char *text = cap->err && *cap->err ? cap->err : cap->out, *found = text ? strstr(text, "Error: ") : NULL;
    if (found) text = found + strlen("Error: ");
    if (text) text[strcspn(text, "\n")] = '\0';
    (void)wake_fail(error, code, cap->timeout ? "it took too long and was stopped" : text && *text ? text : fallback, next);
}
int wake_hydra(char *argv[], char **output, struct wake_error *error) {
    struct f_capture cap = {0};
    int result;
    argv[0] = (char *)f_hydra;
    result = f_run(argv, NULL, 0, 300, &cap) || cap.status ? -1 : 0;
    if (result) said(&cap, "the command failed without a message", error, "command_failed", NULL);
    else if (output) { *output = cap.out; cap.out = NULL; }
    f_capture_free(&cap);
    return result;
}
json_object *wake_heads(struct wake_error *error) {
    char *argv[] = {NULL, (char *)"list", (char *)"--json", NULL}, *text = NULL;
    json_object *answer, *heads;
    if (wake_hydra(argv, &text, error)) return NULL;
    answer = f_parse(text ? text : "");
    heads = json_object_get(f_field(f_field(answer, "data"), "sessions"));
    json_object_put(answer); free(text);
    if (json_object_is_type(heads, json_type_array)) return heads;
    json_object_put(heads);
    (void)wake_fail(error, "command_failed", "hydra list gave no answer", NULL);
    return NULL;
}

static json_object *check_command(const char *command, json_object *problems, struct wake_error *error) {
    char *argv[] = {(char *)"sh", (char *)"-c", (char *)command, NULL};
    struct f_capture cap = {0};
    json_object *events = NULL;
    if (f_run(argv, NULL, 0, 120, &cap) || cap.status) said(&cap, "the check command failed without a message", error, "check_failed", "run the command yourself to see why");
    else events = wake_parse(cap.out ? cap.out : "", problems);
    f_capture_free(&cap);
    return events;
}
static json_object *check_time(struct wake_error *error) {
    json_object *events, *event;
    char id[40];
    if (f_format(id, sizeof(id), "time-%lld", (long long)time(NULL))) {
        (void)wake_fail(error, "check_failed", "the time could not be read", NULL);
        return NULL;
    }
    events = json_object_new_array(); event = json_object_new_object();
    f_string_add(event, "id", id); f_string_add(event, "from", "member"); f_string_add(event, "title", "Time to check");
    f_string_add(event, "url", ""); f_string_add(event, "text", ""); f_string_add(event, "about", "time");
    json_object_array_add(events, event);
    return events;
}
json_object *wake_check(struct wake *wake, json_object *heads, json_object *problems, struct wake_error *error) {
    const char *source = f_string(wake->config, "source"), *argument = f_string(wake->config, "argument");
    if (!strcmp(source, "github")) return wake_github(argument ? argument : "all", heads, problems, error);
    if (!strcmp(source, "command") && argument) return check_command(argument, problems, error);
    return !strcmp(source, "time") ? check_time(error) : json_object_new_array();
}

static bool in_state(json_object *record, const char *state) { return !strcmp(f_string(record, "state"), state); }
static int set_state(const struct wake *wake, json_object *record, const char *state, const char *problem) {
    f_string_add(record, "state", state);
    f_nullable_add(record, "problem", problem);
    return wake_event_save(wake, record);
}
static int replace_older(const struct wake *wake, json_object *records, const char *about) {
    size_t i, count = json_object_array_length(records);
    for (i = 0; *about && i < count; i++) {
        json_object *record = json_object_array_get_idx(records, i);
        if ((in_state(record, WAKE_READY) || in_state(record, WAKE_WAITING)) && !strcmp(f_string(f_field(record, "event"), "about"), about) &&
            set_state(wake, record, WAKE_REPLACED, NULL)) return -1;
    }
    return 0;
}
static const char *first_state(const struct wake *wake, json_object *event, bool known) {
    const char *trust = f_string(wake->config, "trust");
    if (known) return WAKE_KNOWN;
    return !strcmp(f_string(event, "from"), "member") || (trust && !strcmp(trust, "everyone")) ? WAKE_READY : WAKE_WAITING;
}
/* Records the events that are new; their number, or -1. */
static int take_in(const struct wake *wake, json_object *events, json_object *records, bool known) {
    size_t i, count = json_object_array_length(events);
    int added = 0;
    for (i = 0; i < count; i++) {
        json_object *event = json_object_array_get_idx(events, i), *record;
        if (wake_event_known(wake, f_string(event, "id"))) continue;
        if (replace_older(wake, records, f_string(event, "about"))) return -1;
        record = json_object_new_object();
        json_object_object_add(record, "event", json_object_get(event));
        f_int_add(record, "recorded_at", (int64_t)time(NULL)); f_int_add(record, "order", (int64_t)i);
        f_nullable_int_add(record, "started_at", -1); f_nullable_add(record, "branch", NULL);
        json_object_array_add(records, record);
        if (set_state(wake, record, first_state(wake, event, known), NULL)) return -1;
        added++;
    }
    return added;
}

static json_object *head_of(json_object *heads, json_object *record) {
    const char *branch = f_string(record, "branch");
    size_t i, count = json_object_array_length(heads);
    for (i = 0; branch && i < count; i++) {
        json_object *head = json_object_array_get_idx(heads, i);
        if (f_equal(head, "branch", record, "branch")) return head;
    }
    return NULL;
}
static bool open_head(json_object *heads, json_object *record) {
    const char *status = f_string(head_of(heads, record), "status");
    return status && !strcmp(status, "active");
}
/* How many more agents may start now: within the last day and at once. */
static int room(const struct wake *wake, json_object *records, json_object *heads) {
    int day = json_object_get_int(f_field(wake->config, "per_day")), open = json_object_get_int(f_field(wake->config, "at_once"));
    int64_t since = (int64_t)time(NULL) - DAY;
    size_t i, count = json_object_array_length(records);
    for (i = 0; i < count; i++) {
        json_object *record = json_object_array_get_idx(records, i);
        if (json_object_get_int64(f_field(record, "started_at")) > since) day--;
        if (in_state(record, WAKE_STARTED) && open_head(heads, record)) open--;
    }
    return day < open ? day : open;
}

static int spawn(const struct wake *wake, const char *branch, const char *prompt, struct wake_error *error) {
    const char *profile = f_string(wake->config, "profile");
    char path[F_PATH];
    char *argv[] = {NULL, (char *)"spawn", (char *)branch, (char *)"--prompt-file", path, profile ? (char *)"--profile" : NULL, (char *)profile, NULL};
    if (f_path(path, sizeof(path), wake->directory, "prompt") || f_write(path, prompt, strlen(prompt), true))
        return wake_fail(error, "write_failed", "the instructions for the agent could not be saved", NULL);
    return wake_hydra(argv, NULL, error);
}
/* A later try gets a branch of its own: the first may have left a head. */
static int name_branch(const struct wake *wake, json_object *record, char branch[WAKE_BRANCH]) {
    int tries = json_object_get_int(f_field(record, "tries")) + 1;
    char digest[9];
    wake_digest(f_string(f_field(record, "event"), "id"), digest, 8);
    f_int_add(record, "tries", tries);
    if (tries == 1) return f_format(branch, WAKE_BRANCH, "wake-%s-%s", wake->name, digest);
    return f_format(branch, WAKE_BRANCH, "wake-%s-%s-%d", wake->name, digest, tries);
}
/* Marked as started first: whatever happens next, an event starts one agent. */
static int start(const struct wake *wake, json_object *record) {
    struct wake_error error = {0};
    char branch[WAKE_BRANCH], *prompt = wake_prompt(wake->config, record);
    int result = -1;
    if (prompt && !name_branch(wake, record, branch)) {
        f_string_add(record, "branch", branch);
        f_int_add(record, "started_at", (int64_t)time(NULL));
        if (!set_state(wake, record, WAKE_STARTED, NULL)) result = spawn(wake, branch, prompt, &error);
        else (void)wake_fail(&error, "write_failed", "the event could not be saved", NULL);
        if (result) (void)set_state(wake, record, WAKE_FAILED, error.message);
    }
    free(prompt);
    return result;
}
/* An agent profile of none makes a head in which nobody works. */
static void without_agent(const struct wake *wake, json_object *started) {
    struct wake_error error = {0};
    json_object *heads = json_object_array_length(started) ? wake_heads(&error) : NULL;
    size_t i, count = heads ? json_object_array_length(started) : 0;
    for (i = 0; i < count; i++) {
        json_object *record = json_object_array_get_idx(started, i);
        const char *agent = f_string(head_of(heads, record), "ai");
        if (agent && strcmp(agent, "none")) continue;
        (void)set_state(wake, record, WAKE_FAILED, "its head has no agent; choose one with hydra agent default, or --profile when you add the wake");
    }
    json_object_put(heads);
}
static json_object *start_ready(const struct wake *wake, json_object *records, json_object *heads) {
    json_object *started = json_object_new_array();
    int left = room(wake, records, heads);
    size_t i, count = json_object_array_length(records);
    for (i = 0; i < count && left > 0 && !f_stopped; i++) {
        json_object *record = json_object_array_get_idx(records, i);
        if (!in_state(record, WAKE_READY)) continue;
        left--;
        if (!start(wake, record)) json_object_array_add(started, json_object_get(record));
    }
    without_agent(wake, started);
    return started;
}
static int64_t count_state(json_object *records, const char *state) {
    int64_t found = 0;
    size_t i, count = json_object_array_length(records);
    for (i = 0; i < count; i++) found += in_state(json_object_array_get_idx(records, i), state);
    return found;
}
json_object *wake_take(struct wake *wake, json_object *events, json_object *heads, bool known, struct wake_error *error) {
    json_object *records = wake_events(wake, error), *result;
    int added;
    if (!records) return NULL;
    added = take_in(wake, events, records, known);
    if (added < 0) {
        json_object_put(records);
        (void)wake_fail(error, "write_failed", "an event could not be saved", NULL);
        return NULL;
    }
    result = json_object_new_object();
    f_string_add(result, "wake", wake->name);
    f_int_add(result, "new", added);
    json_object_object_add(result, "started", known ? json_object_new_array() : start_ready(wake, records, heads));
    f_int_add(result, "waiting", count_state(records, WAKE_WAITING));
    f_int_add(result, "ready", count_state(records, WAKE_READY));
    f_int_add(result, "failed", count_state(records, WAKE_FAILED));
    json_object_put(records);
    return result;
}
