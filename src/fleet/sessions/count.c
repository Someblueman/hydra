#include "fleet/sessions/sessions.h"
#include <string.h>

/* Seconds of [from, to) in which somebody was watching. */
static int64_t watched(const struct coverage *coverage, int64_t from, int64_t to) {
    size_t low = 0, high = coverage->count; int64_t total = 0;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (coverage->intervals[middle].last <= from) low = middle + 1; else high = middle;
    }
    for (; low < coverage->count && coverage->intervals[low].first < to; low++) {
        const struct coverage_interval *one = &coverage->intervals[low];
        int64_t start = one->first > from ? one->first : from, end = one->last < to ? one->last : to;
        if (end > start) total += end - start;
    }
    return total;
}
void session_advance(const struct session_reading *reading, struct session *session, int64_t at) {
    enum session_activity state = session->reported ? session->reported : session->inferred; int64_t length = at - session->cursor, seen;
    if (!session->counted || session->finished || session->started == SESSION_UNKNOWN || length <= 0) return;
    /* What an adapter reports is exact; what was inferred holds only where
     * somebody was watching. */
    seen = session->reported ? length : state ? watched(&reading->coverage, session->cursor, at) : 0;
    if (state == SESSION_ACTIVE) session->active += seen; else session->quiet += seen;
    session->unobserved += length - seen;
    if (session->reported) session->by_adapter += length;
    session->cursor = at;
}

static void begin(struct session_reading *reading, struct session *session, const struct session_event *event) {
    /* A start may come after later events of a session whose beginning was unknown. */
    if (session->counted && session->started != SESSION_UNKNOWN) return;
    if (!session->counted && reading->sessions >= reading->most) { reading->full = true; return; }
    if (!session->counted) reading->sessions++;
    session->counted = true; session->finished = false; session->state = SESSION_OPEN;
    session->started = event ? event->at : SESSION_UNKNOWN; session->cursor = event ? event->at : 0; session->ended = SESSION_UNKNOWN;
    session->headless = event && event->headless;
    memcpy(session->profile, event ? event->profile : "", event ? sizeof(session->profile) : 1);
    session->inferred = session->reported = SESSION_NOTHING;
}
/* A session whose start is no longer in the log is still a session. */
static bool known(struct session_reading *reading, struct session *session) {
    if (!session->counted && !session->failed) begin(reading, session, NULL);
    return session->counted;
}
static void finish(const struct session_reading *reading, struct session *session, int64_t at, enum session_state state) {
    if (!session->counted || session->finished) return;
    session_advance(reading, session, at);
    session->ended = at; session->state = state; session->finished = true;
}
static bool covered(const struct session *session, bool activity, int64_t sequence) {
    return session->summarised || sequence <= (activity ? session->activities : session->events);
}
static void superseded(struct session_head *head, const struct session_event *event, bool activity, int64_t sequence) {
    struct session *previous = *event->previous ? session_of(head, event->previous) : NULL;
    if (previous && !covered(previous, activity, sequence)) finish(head->reading, previous, event->at, SESSION_SUPERSEDED);
}
/* An adapter's report holds until the next observation of the instance. */
static void observed(struct session_reading *reading, struct session *session, const struct session_event *event) {
    session_advance(reading, session, event->at);
    session->reported = event->activity;
}
/* A state began at since, not when it was noticed. */
static void changed(struct session_reading *reading, struct session *session, const struct session_event *event) {
    session_advance(reading, session, event->since > event->at ? event->at : event->since);
    session->inferred = event->activity;
}
static void spawn_failed(struct session *session) {
    session->failed = true;
    if (session->counted && session->started == SESSION_UNKNOWN) session->dropped = true;
}
void session_count(struct session_head *head, const struct session_event *event, bool activity, int64_t sequence) {
    struct session_reading *reading = head->reading; struct session *session;
    if (event->kind == SESSION_RESUMED) superseded(head, event, activity, sequence);
    session = session_of(head, event->id);
    if (!session || covered(session, activity, sequence)) return;
    if (event->kind == SESSION_STARTED || event->kind == SESSION_RESUMED) begin(reading, session, event);
    else if (event->kind == SESSION_SPAWN_FAILED) spawn_failed(session);
    else if (!known(reading, session)) return;
    else if (event->kind == SESSION_TORN_DOWN) finish(reading, session, event->at, SESSION_ENDED);
    else if (event->kind == SESSION_DECLARED) memcpy(session->outcome, event->outcome, sizeof(session->outcome));
    else if (event->kind == SESSION_OBSERVED) observed(reading, session, event);
    else if (event->kind == SESSION_CHANGED) changed(reading, session, event);
}

/* Time before the coverage history began is unknown, and a session that nobody
 * observed has no known active and quiet time: neither is zero. */
struct session_times session_times(const struct session_reading *reading, const struct session *session) {
    struct session_times times = {SESSION_UNKNOWN, SESSION_UNKNOWN, SESSION_UNKNOWN, SESSION_UNKNOWN, "unknown"};
    if (session->started == SESSION_UNKNOWN || session->started < reading->coverage.unknown_before || session->damaged) return times;
    times.unobserved = session->unobserved; times.reported = session->by_adapter; times.coverage = "unobserved";
    if (session->active + session->quiet > 0) { times.active = session->active; times.quiet = session->quiet; times.coverage = "observed"; }
    return times;
}
/* An observer adds to its newest interval only soon after its end. */
bool session_coverage_final(const struct session_reading *reading, int64_t at) {
    const struct coverage *coverage = &reading->coverage; int64_t last = coverage->count ? coverage->intervals[coverage->count - 1].last : 0;
    return !coverage->count || last >= at || reading->now >= last + COVERAGE_STALE;
}
