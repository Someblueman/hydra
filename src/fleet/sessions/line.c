#include "fleet/sessions/sessions.h"
#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include <stdlib.h>
#include <string.h>

/* A line that is longer is no event of Hydra's. */
#define LINE_MOST 32768U

/* The string of "key" in text; "" when there is none, when it has escapes and
 * when it does not fit. */
static void string_of(const char *text, const char *key, char *out, size_t size) {
    size_t length = strlen(key), end; const char *at = text;
    *out = '\0';
    while ((at = strstr(at, key)) && !(at > text && at[-1] == '"' && !strncmp(at + length, "\":\"", 3))) at += length;
    if (!at) return;
    at += length + 3; end = strcspn(at, "\"\\");
    if (at[end] != '"' || end >= size) return;
    memcpy(out, at, end); out[end] = '\0';
}
static int64_t number_of(const char *text, const char *key) {
    const char *at = strstr(text, key); char digits[12]; size_t length;
    if (!at) return -1;
    at += strlen(key); length = strspn(at, "0123456789");
    if (!length || length >= sizeof(digits)) return -1;
    memcpy(digits, at, length); digits[length] = '\0';
    return event_number(digits, SESSION_TIME_MAX);
}

static int part(const char *text, size_t digits) {
    int value = 0;
    while (digits--) value = value * 10 + (*text++ - '0');
    return value;
}
/* "2026-11-10T14:02:59Z" in seconds since 1970; 0 when it is no time. */
static int64_t time_of(const char *text) {
    static const char form[] = "0000-00-00T00:00:00Z"; int64_t year; int month, day;
    if (strlen(text) != sizeof(form) - 1) return 0;
    for (size_t i = 0; form[i]; i++) if (form[i] == '0' ? text[i] < '0' || text[i] > '9' : text[i] != form[i]) return 0;
    year = part(text, 4); month = part(text + 5, 2); day = part(text + 8, 2);
    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31) return 0;
    if (month <= 2) { year--; month += 12; }
    return (365 * year + year / 4 - year / 100 + year / 400 + (153 * (month - 3) + 2) / 5 + day - 719469) * 86400 +
        part(text + 11, 2) * 3600 + part(text + 14, 2) * 60 + part(text + 17, 2);
}

static bool matters(const char *line, bool activity) {
    return strstr(line, "\"type\":\"activity.changed\"") || (!activity && strstr(line, "\"type\":\"lifecycle."));
}
static bool line_add(struct session_line **lines, size_t *count, size_t *room, struct session_line one) {
    if (*count == *room) {
        struct session_line *grown = realloc(*lines, (*room = *room * 2 + 64) * sizeof(*grown));
        if (!grown) return false;
        *lines = grown;
    }
    (*lines)[(*count)++] = one;
    return true;
}
bool session_lines(char *text, bool activity, struct session_line **lines, size_t *count, int64_t *last) {
    size_t room = *count;
    for (char *line = text, *end; *line; line = end) {
        struct session_line one = {.text = line};
        end = line + strcspn(line, "\n"); if (*end) *end++ = '\0';
        if ((one.sequence = number_of(line, "\"sequence\":")) < 0) continue;
        if (one.sequence > *last) *last = one.sequence;
        if (!matters(line, activity) || (activity && (one.before = number_of(line, "\"head_next_sequence\":")) < 0)) continue;
        if (!line_add(lines, count, &room, one)) return false;
    }
    return true;
}

static bool word(const char *text, const char *const words[]) {
    while (*words && strcmp(text, *words)) words++;
    return *words != NULL;
}
static enum session_activity activity_of(const char *text, const char *active, const char *quiet) {
    return !strcmp(text, active) ? SESSION_ACTIVE : !strcmp(text, quiet) ? SESSION_QUIET : SESSION_NOTHING;
}
static const struct { const char *type; enum session_kind kind; } kinds[] = {
    {"lifecycle.started", SESSION_STARTED}, {"lifecycle.resumed", SESSION_RESUMED}, {"lifecycle.spawn-failed", SESSION_SPAWN_FAILED},
    {"lifecycle.torn-down", SESSION_TORN_DOWN}, {"lifecycle.declared", SESSION_DECLARED}, {"lifecycle.observed", SESSION_OBSERVED},
    {"activity.changed", SESSION_CHANGED}, {NULL, SESSION_NO_EVENT}};
static void started(struct session_event *event, const char *payload) {
    static const char safe[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-"; char mode[16];
    string_of(payload, "profile", event->profile, sizeof(event->profile));
    if (event->profile[strspn(event->profile, safe)]) event->profile[0] = '\0';
    string_of(payload, "terminal_mode", mode, sizeof(mode)); event->headless = !strcmp(mode, "headless");
    string_of(payload, "previous_instance_id", event->previous, sizeof(event->previous));
}
/* Only an adapter knows whether an agent works; Hydra knows that it runs. */
static void observed(struct session_event *event, const char *line, const char *payload) {
    const char *actor = strstr(line, "\"actor\":{"); char source[32] = "", status[32];
    if (actor) string_of(actor, "id", source, sizeof(source));
    string_of(payload, "status", status, sizeof(status));
    if (!strcmp(source, "adapter")) event->activity = activity_of(status, "running", "idle");
}
static bool changed(struct session_event *event, const char *payload) {
    char state[16];
    string_of(payload, "state", state, sizeof(state));
    event->activity = activity_of(state, "active", "quiet"); event->since = number_of(payload, "\"since\":");
    return event->activity != SESSION_NOTHING && event->since >= 0;
}
static bool declared(struct session_event *event, const char *payload) {
    static const char *const outcomes[] = {"done", "failed", "blocked", "abandoned", "canceled", NULL};
    string_of(payload, "outcome", event->outcome, sizeof(event->outcome));
    return word(event->outcome, outcomes);
}
/* False for a line that is not a whole event of an instance. */
static bool event_read(struct session_event *event, const char *line) {
    size_t length = strlen(line), at = 0; char type[40], when[24];
    if (length > LINE_MOST || strncmp(line, "{\"schema_version\":1,", 20) || strcmp(line + length - 2, "}}")) return false;
    string_of(line, "type", type, sizeof(type)); string_of(line, "instance_id", event->id, sizeof(event->id)); string_of(line, "occurred_at", when, sizeof(when));
    while (kinds[at].type && strcmp(type, kinds[at].type)) at++;
    event->kind = kinds[at].kind; event->at = time_of(when);
    return f_valid_id(event->id, "instance_") && event->at;
}
struct session_event session_event(const char *line) {
    struct session_event event = {0}; const char *payload = strstr(line, "\"payload\":{"); bool whole = event_read(&event, line);
    if (!payload) payload = line;
    if (whole && (event.kind == SESSION_STARTED || event.kind == SESSION_RESUMED)) started(&event, payload);
    else if (whole && event.kind == SESSION_OBSERVED) observed(&event, line, payload);
    else if (whole && event.kind == SESSION_CHANGED) whole = changed(&event, payload);
    else if (whole && event.kind == SESSION_DECLARED) whole = declared(&event, payload);
    if (!whole) event.kind = SESSION_NO_EVENT;
    return event;
}
