#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdio.h>

static bool emit(const struct event_stream *stream, const struct event_new *event, char id[32]) {
    char directory[F_PATH];
    return !f_format(directory, sizeof(directory), "%s/events", stream->directory) && !f_mkdirs(directory) && event_append(stream, stream->file, event, id);
}
bool event_record(const struct event_stream *stream, const struct event_new *event, char id[32]) {
    char given[32]; bool done;
    if (!event_lock(stream, "event append")) return false;
    done = emit(stream, event, id ? id : given);
    event_unlock(stream);
    if (done) event_announce(stream, event->type, event->payload);
    return done;
}
/* It also says which number the head's next lifecycle event has, so that the
 * two logs can be read in the order they were written. */
static bool activity(const struct event_stream *stream, const char *instance, const char *payload, char id[32]) {
    char file[F_PATH], extra[64]; int64_t next = event_next_sequence(stream->file);
    const struct event_new event = {.instance = instance, .type = "activity.changed", .actor_kind = "observer", .actor = "tmux", .payload = payload, .extra = extra};
    if (next < 0) { fputs("Error: the head event log has no valid sequence; repair it before recording activity\n", stderr); return false; }
    return f_valid_id(instance, "instance_") && !f_format(extra, sizeof(extra), ",\"head_next_sequence\":%" PRId64, next) &&
        !f_format(file, sizeof(file), "%s/instances/%s/activity.jsonl", stream->directory, instance) && event_append(stream, file, &event, id);
}
bool event_record_activity(const struct event_stream *stream, const char *instance, const char *payload, char id[32]) {
    char given[32]; bool done;
    if (!event_lock(stream, "event append")) return false;
    done = activity(stream, instance, payload, id ? id : given);
    event_unlock(stream);
    return done;
}
