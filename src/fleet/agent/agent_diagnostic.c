#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/agent/agent.h"
#include <stdlib.h>
#include <string.h>

json_object *agent_excerpt_of(const char *text, size_t size, size_t dropped) {
    json_object *excerpt; char *copy; size_t at = 0;
    if (!text || !size || !(copy = malloc(AGENT_DIAGNOSTIC_LIMIT + 1))) return NULL;
    while (at < size) {
        size_t length = f_utf8_sequence((const unsigned char *)text + at, size - at);
        size_t width = length ? length : 1;
        if (at + width > AGENT_DIAGNOSTIC_LIMIT) break;
        if (!length || !text[at]) copy[at] = '?';
        else memcpy(copy + at, text + at, length);
        at += width;
    }
    excerpt = json_object_new_object();
    json_object_object_add(excerpt, "text", json_object_new_string_len(copy, (int)at));
    json_object_object_add(excerpt, "bytes", json_object_new_int64((int64_t)(size + dropped)));
    json_object_object_add(excerpt, "truncated", json_object_new_boolean(at < size || dropped));
    free(copy); return excerpt;
}
json_object *agent_excerpt(const char *text, size_t size) { return agent_excerpt_of(text, size, 0); }

/* Why status observations were lost: how many, the last failed ingest, and the
 * latest provider status that never reached lifecycle state, if any. */
static json_object *observation_diagnostic(const struct agent_stream *stream) {
    json_object *observation;
    bool unrecorded = stream->pending_status[0] && strcmp(stream->pending_status, stream->recorded_status);
    if (!stream->observation_failures) return NULL;
    observation = json_object_new_object();
    json_object_object_add(observation, "failures", json_object_new_int64((int64_t)stream->observation_failures));
    json_object_object_add(observation, "exit_status", json_object_new_int(stream->observation_exit));
    json_object_object_add(observation, "timed_out", json_object_new_boolean(stream->observation_timed_out));
    json_object_object_add(observation, "stderr", json_object_get(stream->observation_error));
    json_object_object_add(observation, "unrecorded_status", unrecorded ? json_object_new_string(stream->pending_status) : NULL);
    return observation;
}

bool agent_unfinished(const struct agent_stream *stream) {
    return stream->ended == AGENT_NOT_ENDED && agent_reports_end(stream->adapter);
}
void agent_diagnose(json_object *record, const struct agent_stream *stream, const struct f_capture *cap, int status) {
    json_object *diagnostic, *out = NULL, *err = NULL, *observation = observation_diagnostic(stream);
    bool unfinished;
    size_t from = stream->malformed ? stream->line_start : stream->consumed;
    if (status) {
        if (strcmp(stream->adapter, "none") && from < cap->out_bytes) out = agent_excerpt_of(cap->out + from, cap->out_bytes - from, stream->undecoded);
        err = agent_excerpt_of(cap->err, cap->err_bytes, stream->dropped[1]);
    }
    /* It ended by itself without an error, but never said that it was done. */
    unfinished = status == 1 && !cap->status && agent_unfinished(stream);
    if (!out && !err && !observation && !unfinished) return;
    diagnostic = json_object_new_object();
    json_object_object_add(diagnostic, "stdout", out);
    json_object_object_add(diagnostic, "stderr", err);
    if (unfinished) json_object_object_add(diagnostic, "unfinished", json_object_new_boolean(true));
    if (observation) json_object_object_add(diagnostic, "observation", observation);
    json_object_object_add(record, "diagnostic", diagnostic);
}
