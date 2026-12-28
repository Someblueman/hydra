#include "fleet/reports/reports.h"
#include "fleet/events/events.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static bool say(const char *format, const char *branch) {
    fputs("Error: ", stderr); fprintf(stderr, format, branch); fputc('\n', stderr);
    return false;
}
static bool running(const struct f_head *head) {
    return f_record_is(head->directory, "desired-state", "running") || f_record_is(head->directory, "desired-state", "stopping");
}
static bool has_terminal(const struct report_head *found) {
    char mode[32];
    f_record_copy(found->head.directory, "terminal-mode", mode, sizeof(mode));
    return (!*mode || !strcmp(mode, "interactive")) && !f_record_is(found->directory, "session", "-");
}
static bool observable(const struct report_head *found, const struct report_activity *report) {
    if (strcmp(found->instance, report->instance)) return say("stale activity for non-current instance", report->branch);
    if (!has_terminal(found)) return say("head '%s' has no terminal to observe; its owner reports its status", report->branch);
    return running(&found->head) || say("head '%s' is not running", report->branch);
}
static bool record_change(const struct report_head *found, const struct report_activity *report) {
    struct event_stream stream; char payload[128]; int64_t since = report->since, started = f_record_number(found->directory, "started-at");
    if (since < started) since = started; /* it cannot have begun before its instance */
    return !f_format(payload, sizeof(payload), "{\"state\":\"%s\",\"since\":%" PRId64 ",\"source\":\"tmux\",\"confidence\":\"inferred\"}", report->state, since) &&
        event_stream_of(&stream, found->head.project, found->head.id) && event_record_activity(&stream, found->instance, payload, NULL) &&
        f_record_put(found->directory, "activity-state", report->state);
}
/* Under the head's activity lock: several observers never record a change
 * twice, and nothing is added to a session after teardown summarised it. */
static bool record_locked(const struct report_head *found, const struct report_activity *report, bool *changed) {
    if (!f_record_is(found->head.directory, "current-instance", report->instance)) return say("stale activity for non-current instance", report->branch);
    if (!running(&found->head)) return say("head '%s' is not running", report->branch);
    *changed = !f_record_is(found->directory, "activity-state", report->state);
    return !*changed || record_change(found, report);
}
bool report_activity(const struct report_activity *report, bool *changed) {
    struct report_head found; char lock[160]; int64_t now = (int64_t)time(NULL); bool done;
    if (!report_head_load(&found, report->branch) || !observable(&found, report)) return false;
    if (report->since > now) return say("activity cannot begin in the future", report->branch);
    if (f_format(lock, sizeof(lock), "activity_%s_%s", found.head.project, found.head.id) || !f_lock(lock, "record activity")) return false;
    done = record_locked(&found, report, changed);
    f_unlock(lock);
    if (done && !coverage_beat(found.head.project, now, COVERAGE_INTERVALS)) fputs("Warning: this time counts as unwatched, because observer coverage was not recorded\n", stderr);
    return done;
}
