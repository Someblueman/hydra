#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool word(const char *text) { return *text && strspn(text, "abcdefghijklmnopqrstuvwxyz0123456789._-") == strlen(text); }
static bool acceptable(const struct event_new *event) {
    json_object *payload = strchr(event->payload, '\n') ? NULL : f_parse(event->payload); bool object = json_object_is_type(payload, json_type_object);
    json_object_put(payload);
    return object && *event->payload == '{' && f_valid_id(event->instance, "instance_") && word(event->type);
}
static void add_json(struct hydra_text *text, const char *value) {
    json_object *string = json_object_new_string(value);
    if (string) hydra_text_add(text, json_object_to_json_string_ext(string, JSON_C_TO_STRING_PLAIN | JSON_C_TO_STRING_NOSLASHESCAPE));
    else text->failed = true;
    json_object_put(string);
}
/* Made like the ids of lib/identity.sh: a kind and 20 hexadecimal digits. */
static bool new_id(const struct event_stream *stream, const char *instance, int64_t sequence, char id[32]) {
    char seed[320], digest[65];
    if (f_format(seed, sizeof(seed), "evt|%s|%s|%s|%" PRId64 "|%lld|%ld", stream->project, stream->head, instance, sequence, (long long)time(NULL), (long)getpid())) return false;
    f_sha256_text(seed, strlen(seed), digest);
    return !f_format(id, 32, "evt_%.20s", digest);
}
static char *line_of(const struct event_stream *stream, const struct event_new *event, int64_t sequence, const char *id) {
    struct hydra_text text = {0}; char when[32]; time_t now = time(NULL); struct tm utc;
    if (!gmtime_r(&now, &utc) || !strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &utc)) return NULL;
    hydra_text_format(&text, "{\"schema_version\":1,\"event_id\":\"%s\",\"sequence\":%" PRId64 "%s,\"occurred_at\":\"%s\",\"project_id\":\"%s\",\"head_id\":\"%s\",\"instance_id\":\"%s\",\"run_id\":null,\"type\":\"%s\",\"actor\":{\"kind\":",
        id, sequence, event->extra, when, stream->project, stream->head, event->instance, event->type);
    add_json(&text, event->actor_kind); hydra_text_add(&text, ",\"id\":"); add_json(&text, event->actor);
    hydra_text_add(&text, "},\"payload\":"); hydra_text_add(&text, event->payload); hydra_text_add(&text, "}\n");
    return hydra_text_take(&text);
}
/* An event whose newline was lost gets it now, or two events would share a
 * line. */
static bool ends_in_newline(int fd) {
    struct stat st; char last;
    return !fstat(fd, &st) && (!st.st_size || (pread(fd, &last, 1, st.st_size - 1) == 1 && last == '\n') || !f_append(fd, "\n", 1, false));
}
static bool put(const char *file, const char *line) {
    int fd = open(file, O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600); bool done;
    if (fd < 0) return false;
    done = ends_in_newline(fd) && !f_append(fd, line, strlen(line), false);
    return !close(fd) && done;
}
static bool refuse(const char *why) { fprintf(stderr, "Error: %s\n", why); return false; }
bool event_append(const struct event_stream *stream, const char *file, const struct event_new *event, char id[32]) {
    int64_t sequence; char *line; bool done;
    if (!acceptable(event)) return refuse("that is not an event");
    if ((sequence = event_next_sequence(file)) < 0)
        return refuse("the head's events, their cursor or their archive are damaged; see hydra events verify and hydra events repair");
    if (sequence >= EVENT_SEQUENCE_MAX || !new_id(stream, event->instance, sequence, id) || !(line = line_of(stream, event, sequence, id)))
        return refuse("the event could not be made");
    if (strlen(line) - 1 > EVENT_LINE_MAX) { free(line); return refuse("the event is longer than 32768 bytes"); }
    done = put(file, line) && event_cursor_save(file, sequence + 1);
    if (!done) fprintf(stderr, "Error: the event could not be saved: %s\n", strerror(errno));
    free(line);
    return done;
}
