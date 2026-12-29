#include "fleet/events/events.h"
#include "fleet/phone/phone.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Notifications: the project's .git/hydra/notifications has a line "EVENT SINK
 * SECONDS" for each event that the user wants to hear of, at most once in that
 * time. */
#define NOTICES "notifications"
static const char *const announced[] = {"lifecycle.started", "lifecycle.declared", "lifecycle.observed", "lifecycle.resumed", "lifecycle.teardown-requested",
    "lifecycle.torn-down", "lifecycle.spawn-failed", "lifecycle.waiting", "lifecycle.turn-ended", NULL};
static const char *const sinks[] = {"terminal", "desktop", NULL};
struct notice { char event[64], sink[16]; int64_t seconds; };

static bool host_directory(char directory[F_PATH]) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL}, *common = f_answer_path(argv);
    bool known = common && *common && !f_path(directory, F_PATH, common, "hydra");
    free(common);
    return known;
}
/* The rules, to free; "" when there are none, NULL when they cannot be read. */
static char *rules_read(const char *directory) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), directory, NOTICES)) return NULL;
    return f_present(path) == F_MISSING ? calloc(1, 1) : f_read(path, F_LIMIT);
}
static bool number(const char *text, int64_t *value) {
    *value = strtoll(text, NULL, 10);
    return *text && strlen(text) < 10 && strspn(text, "0123456789") == strlen(text);
}
static bool notice_read(struct notice *notice, char *line) {
    char *rest = NULL, *event = strtok_r(line, " ", &rest), *sink = strtok_r(NULL, " ", &rest), *seconds = strtok_r(NULL, " ", &rest);
    return seconds && !strtok_r(NULL, " ", &rest) && !f_copy(notice->event, sizeof(notice->event), event) && !f_copy(notice->sink, sizeof(notice->sink), sink) && number(seconds, &notice->seconds);
}

/* True when the program ran and succeeded. */
static bool ran(char *const argv[], const char *text) {
    struct f_capture cap = {0}; bool done = !f_run(argv, text, strlen(text), 10, &cap) && !cap.status;
    f_capture_free(&cap);
    return done;
}
static void deliver(const char *sink, const char *message) {
    static const char script[] = "on run argv\n  display notification (item 1 of argv) with title \"Hydra\"\nend run\n";
    char *mac[] = {(char *)"osascript", (char *)"-", (char *)message, NULL}, *other[] = {(char *)"notify-send", (char *)"Hydra", (char *)message, NULL};
    if (!strcmp(sink, "desktop") && (ran(mac, script) || ran(other, ""))) return;
    fprintf(stderr, "[notify] %s\n", message);
}

/* Two agents that stop at the same time are two things to answer, so these
 * events have a limit for each head. The message never holds the question. */
static const char *words(const char *type, const char *payload, bool *each_head) {
    *each_head = true;
    if (!strcmp(type, "lifecycle.turn-ended")) return "finished its turn";
    if (!strcmp(type, "lifecycle.waiting")) return strstr(payload, "\"kind\":\"question\"") ? "has a question for you" : "needs your permission";
    *each_head = false;
    return type;
}
/* Whether the time since the last one is over; now is then the last one. */
static bool is_due(const struct event_stream *stream, const struct notice *notice, bool each_head) {
    char directory[F_PATH], stamp[160], lock[256]; int64_t now = (int64_t)time(NULL); const char *between = each_head ? "-" : "", *head = each_head ? stream->head : ""; bool due;
    if (f_format(directory, sizeof(directory), "%s/projects/%s/notifications", f_state_root(), stream->project) || f_mkdirs(directory) || f_format(stamp, sizeof(stamp), "%s-%s%s%s", notice->event, notice->sink, between, head) || f_format(lock, sizeof(lock), "notify_%s_%s", stream->project, stamp) || !f_lock(lock, "notification rate limit")) return false;
    due = now - f_record_number(directory, stamp) >= notice->seconds && f_record_put_number(directory, stamp, now);
    f_unlock(lock);
    return due;
}
void event_announce(const struct event_stream *stream, const char *type, const char *payload) {
    char directory[F_PATH], branch[512], message[640], *rules, *rest = NULL; struct notice notice; bool each_head; const char *text = words(type, payload, &each_head);
    if (!f_listed(announced, type) || !host_directory(directory) || !(rules = rules_read(directory))) return;
    f_record_copy(stream->directory, "branch", branch, sizeof(branch));
    for (char *line = strtok_r(rules, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        if (!notice_read(&notice, line) || strcmp(notice.event, type) || !is_due(stream, &notice, each_head)) continue;
        if (!f_format(message, sizeof(message), "%s: %s", *branch ? branch : stream->head, text)) deliver(notice.sink, message);
    }
    free(rules);
}

static int fail(const char *message) { fprintf(stderr, "%s\n", message); return 1; }
/* The rules without the event's, and with the new one unless it is NULL. */
static bool rules_change(const char *directory, const char *event, const char *added) {
    char path[F_PATH], *rules, *rest = NULL, *made; struct hydra_text text = {0}; size_t length = strlen(event); bool done;
    if (f_path(path, sizeof(path), directory, NOTICES) || !(rules = rules_read(directory))) return false;
    for (char *line = strtok_r(rules, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest))
        if (strncmp(line, event, length) || line[length] != ' ') hydra_text_format(&text, "%s\n", line);
    hydra_text_add(&text, added ? added : "");
    made = hydra_text_take(&text);
    done = made && !f_write(path, made, strlen(made), true);
    free(rules); free(made);
    return done;
}
static bool rules_save(const char *event, const char *added) {
    char directory[F_PATH], lock[F_PATH]; bool done;
    if (!host_directory(directory) || f_mkdirs(directory) || f_path(lock, sizeof(lock), directory, NOTICES ".lock") || !f_lock_at(lock, "notification configuration", 100)) return false;
    done = rules_change(directory, event, added);
    f_unlock_at(lock);
    return done;
}
static int enable(int argc, char **argv) {
    const char *sink = "desktop", *interval = "60"; char line[128]; int64_t seconds;
    if (!argc || !*argv[0]) return fail("Usage: hydra notify enable <event> [--sink terminal|desktop] [--interval seconds]");
    for (int i = 1; i < argc; i += 2) {
        const char **value = !strcmp(argv[i], "--sink") ? &sink : !strcmp(argv[i], "--interval") ? &interval : NULL;
        if (!value || i + 1 == argc) return fail("Usage: hydra notify enable <event> [--sink terminal|desktop] [--interval seconds]");
        *value = argv[i + 1];
    }
    if (!f_listed(announced, argv[0]) || !f_listed(sinks, sink) || !number(interval, &seconds) || f_format(line, sizeof(line), "%s %s %" PRId64 "\n", argv[0], sink, seconds) || !rules_save(argv[0], line))
        return fail("Error: invalid notification configuration");
    printf("Enabled %s -> %s (minimum %" PRId64 "s)\n", argv[0], sink, seconds);
    return 0;
}
static int disable(int argc, char **argv) {
    if (argc != 1) return fail("Usage: hydra notify disable <event>");
    if (!f_listed(announced, argv[0])) return fail("Error: there is no such event to notify of");
    if (!rules_save(argv[0], NULL)) return fail("Error: the notification configuration could not be saved");
    printf("Disabled %s\n", argv[0]);
    return 0;
}
static int list(int argc, char **argv) {
    char directory[F_PATH], *rules;
    (void)argv;
    if (argc) return fail("Usage: hydra notify list");
    if (!host_directory(directory) || !(rules = rules_read(directory))) return fail("Error: the notification configuration cannot be read here");
    fputs(*rules ? rules : "No lifecycle notifications enabled\n", stdout);
    free(rules);
    return 0;
}
static int test(int argc, char **argv) {
    if (argc == 1 && !strcmp(argv[0], "phone")) return phone_test();
    if (argc != 1 || !f_listed(sinks, argv[0])) return fail("Usage: hydra notify test <terminal|desktop|phone>");
    deliver(argv[0], "notification test");
    return 0;
}
int notify_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(int argc, char **argv); } actions[] = {{"enable", enable}, {"disable", disable}, {"list", list}, {"test", test},
        {"phone", phone_command}, {"--phone-wait", phone_wait_command}};
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++)
        if (!strcmp(argc ? argv[0] : "list", actions[i].name)) return actions[i].run(argc ? argc - 1 : 0, argv + 1);
    return fail("Usage: hydra notify <enable|disable|list|phone|test>");
}
