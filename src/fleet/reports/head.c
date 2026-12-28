#include "fleet/reports/reports.h"
#include "fleet/events/events.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Heads that work side by side often report at the same moment. The project's
 * state is waited for two seconds, less than the five that an adapter gets. */
#define STATE_TRIES 40

static bool current_instance(struct report_head *found) {
    char name[80];
    f_record_copy(found->head.directory, "current-instance", found->instance, sizeof(found->instance));
    return f_valid_id(found->instance, "instance_") && !f_format(name, sizeof(name), "instances/%s", found->instance) &&
        !f_path(found->directory, sizeof(found->directory), found->head.directory, name) && f_present(found->directory) == F_FOUND;
}
bool report_head_load(struct report_head *found, const char *branch) {
    if (f_copy(found->branch, sizeof(found->branch), branch) || !f_head_of_branch(branch, &found->head)) {
        fprintf(stderr, "Error: no Hydra head for branch '%s'\n", branch);
        return false;
    }
    if (current_instance(found)) return true;
    fprintf(stderr, "Error: head '%s' has no valid current instance\n", branch);
    return false;
}

/* Saves something about the head's current instance under the project's state
 * lock. The head is looked for before the wait, so the lock is short; what may
 * have changed meanwhile is read again. */
struct change { const char *operation, *instance; bool state_held; bool (*save)(const char *directory, const void *report); const void *report; };
static bool state_lock(const struct report_head *found, const struct change *change, char name[96]) {
    return !f_format(name, 96, "state_%s", found->head.project) && (change->state_held || f_lock_within(name, change->operation, STATE_TRIES));
}
static enum report_result change_head(struct report_head *found, const char *branch, const struct change *change) {
    char lock[96]; bool done;
    if (!report_head_load(found, branch)) return REPORT_FAILED;
    if (!state_lock(found, change, lock)) return REPORT_BUSY;
    done = (f_record_is(found->head.directory, "branch", branch) || report_head_load(found, branch)) && current_instance(found) &&
        (!*change->instance || !strcmp(change->instance, found->instance)) && change->save(found->directory, change->report);
    if (!change->state_held) f_unlock(lock);
    return done ? REPORT_DONE : REPORT_FAILED;
}
static bool record_event(const struct report_head *found, const struct event_new *event) {
    struct event_stream stream;
    return event_stream_of(&stream, found->head.project, found->head.id) && event_record(&stream, event, NULL);
}

/* A source is named by an adapter, so it is checked: it becomes a line. */
static bool token(const char *text) {
    return strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == strlen(text);
}
static bool save_observed(const char *directory, const void *of) {
    const struct report_status *report = of;
    return f_record_put(directory, "observed-status", report->status) && f_record_put(directory, "observed-source", report->source) &&
        f_record_put(directory, "observed-confidence", report->confidence) && f_record_put_number(directory, "observed-at", (int64_t)time(NULL)) &&
        f_record_put(directory, "observed-exit-code", report->exit_code);
}
enum report_result report_observed(const struct report_status *report) {
    static const char *const statuses[] = {"starting", "running", "idle", "exited", "failed", "unavailable", NULL};
    static const char *const trust[] = {"exact", "reported", "inferred", "unavailable", NULL};
    const struct change change = {"record observed lifecycle", report->instance, report->state_held, save_observed, report};
    struct report_head found; char payload[160]; enum report_result result;
    if (!f_listed(statuses, report->status) || !f_listed(trust, report->confidence) || !token(report->source) || (*report->exit_code && event_number(report->exit_code, 4294967295LL) < 0)) return REPORT_FAILED;
    if ((result = change_head(&found, report->branch, &change)) != REPORT_DONE) return result;
    if (f_format(payload, sizeof(payload), "{\"status\":\"%s\",\"confidence\":\"%s\",\"exit_code\":%s}", report->status, report->confidence, *report->exit_code ? report->exit_code : "null")) return REPORT_FAILED;
    return record_event(&found, &(struct event_new){found.instance, "lifecycle.observed", "adapter", report->source, payload, ""}) ? REPORT_DONE : REPORT_FAILED;
}

static bool save_declared(const char *directory, const void *of) {
    const struct report_outcome *report = of; char path[F_PATH];
    return f_record_put(directory, "declared-outcome", report->outcome) && !f_path(path, sizeof(path), directory, "outcome-summary") &&
        !f_write(path, report->summary, strlen(report->summary), true);
}
/* The summary of a session that ended names its outcome. */
static bool summary_with(const char *path, const char *outcome) {
    struct hydra_text text = {0}; char *old = f_read(path, F_LIMIT), *made; bool done;
    for (char *line = old, *end; line && *line; line = end) {
        end = line + strcspn(line, "\n"); if (*end) *end++ = '\0';
        if (!strncmp(line, "outcome\t", 8) && !strchr(line + 8, '\t')) hydra_text_format(&text, "outcome\t%s\n", outcome);
        else hydra_text_format(&text, "%s\n", line);
    }
    made = old ? hydra_text_take(&text) : NULL;
    done = made && !f_write(path, made, strlen(made), true);
    free(old); free(made);
    return done;
}
static bool update_summary(const struct report_head *found, const char *outcome) {
    char path[F_PATH], lock[160]; bool done;
    if (f_format(path, sizeof(path), "%s/projects/%s/sessions/%s", f_state_root(), found->head.project, found->instance)) return false;
    if (f_present(path) == F_MISSING) return true;
    if (f_format(lock, sizeof(lock), "activity_%s_%s", found->head.project, found->head.id) || !f_lock(lock, "update session summary")) return false;
    done = summary_with(path, outcome);
    f_unlock(lock);
    return done;
}
enum report_result report_declared(const struct report_outcome *report) {
    static const char *const outcomes[] = {"done", "failed", "blocked", "abandoned", "canceled", NULL}, *const actors[] = {"human", "agent", "adapter", "hydra", NULL};
    const struct change change = {"declare lifecycle outcome", report->instance, false, save_declared, report};
    struct report_head found; char payload[64]; enum report_result result;
    if (!f_listed(outcomes, report->outcome) || !f_listed(actors, report->actor_kind)) return REPORT_FAILED;
    if ((result = change_head(&found, report->branch, &change)) != REPORT_DONE) return result;
    if (f_format(payload, sizeof(payload), "{\"outcome\":\"%s\"}", report->outcome) ||
        !record_event(&found, &(struct event_new){found.instance, "lifecycle.declared", report->actor_kind, report->actor, payload, ""})) return REPORT_FAILED;
    if (!update_summary(&found, report->outcome)) fputs("Warning: the session summary still names the earlier outcome\n", stderr);
    return REPORT_DONE;
}
