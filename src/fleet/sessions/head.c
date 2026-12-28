#include "fleet/sessions/sessions.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>

bool session_reading_open(struct session_reading *reading, const char *directory, int64_t now) {
    char activity[F_PATH], *text; struct coverage *coverage = &reading->coverage; bool real;
    *reading = (struct session_reading){.now = now, .horizon = -1, .largest = F_LIMIT, .most = 4096};
    if (f_copy(reading->project, sizeof(reading->project), directory) || f_path(activity, sizeof(activity), directory, "activity")) return false;
    real = !session_link(activity) && !session_link_in(activity, "coverage");
    if (!real || !(text = session_file(reading, activity, "coverage"))) return real;
    if (!coverage_parse(coverage, text)) {
        /* What cannot be trusted makes all time unknown. */
        free(coverage->intervals);
        *coverage = (struct coverage){.unknown_before = now + 1}; reading->coverage_damaged = true;
    }
    free(text);
    return true;
}
void session_reading_close(struct session_reading *reading) { free(reading->coverage.intervals); }

struct session *session_of(struct session_head *head, const char *id) {
    struct session **at = &head->first;
    while (*at && strcmp((*at)->id, id)) at = &(*at)->next;
    if (*at) return *at;
    if (!(*at = calloc(1, sizeof(**at)))) { head->failed = true; return NULL; }
    if (f_copy((*at)->id, sizeof((*at)->id), id)) { free(*at); *at = NULL; return NULL; }
    (*at)->started = (*at)->ended = SESSION_UNKNOWN;
    (*at)->summarised = session_summarised(head->reading, id);
    return *at;
}

/* --- the instances' own files --- */

static bool instance_logs(struct session_head *head, const char *directory) {
    struct f_names names; bool done;
    if (!session_real_directory(directory)) return true;
    if (!(done = f_names_load(&names, directory, "instance_")) || !names.count) { f_names_free(&names); return done; }
    done = (head->logs = calloc(names.count, sizeof(*head->logs))) != NULL;
    for (size_t i = 0; done && i < names.count; i++) {
        struct session_activity_log *log = &head->logs[head->log_count]; char instance[F_PATH];
        if (!f_valid_id(names.names[i], "instance_") || f_path(instance, sizeof(instance), directory, names.names[i]) || !session_real_directory(instance) || f_copy(log->id, sizeof(log->id), names.names[i])) continue;
        head->log_count++;
        if ((log->text = session_file(head->reading, instance, "activity.jsonl"))) done = session_lines(log->text, true, &log->lines, &log->count, &(int64_t){0});
    }
    f_names_free(&names);
    return done;
}
/* Activity events that are missing between a checkpoint and the log were
 * removed without a record of them, so the session's times are unknown. */
static bool instance_checkpoint(struct session_head *head, const char *directory, struct session_activity_log *log) {
    char instance[F_PATH], *text; struct session *session;
    if (f_path(instance, sizeof(instance), directory, log->id)) return true;
    text = session_file(head->reading, instance, "session-checkpoint"); log->checkpoint = text != NULL;
    if (!text && !log->text) return true;
    /* The summary is looked for last: whoever writes one removes these files
     * only after it. */
    if ((session = session_of(head, log->id)) && !session->summarised) {
        if (text && !session_checkpoint_load(head, session, text)) session->damaged = true;
        if (log->count && log->lines[0].sequence > session->activities + 1) session->damaged = true;
    }
    free(text);
    return session != NULL;
}

/* --- the head's events --- */

struct events { char **texts; size_t text_count; struct session_line *lines; size_t count; int64_t last; };
static bool events_add(struct events *events, char *text) {
    char **grown;
    if (!text) return true;
    if (!(grown = realloc(events->texts, (events->text_count + 1) * sizeof(*grown)))) { free(text); return false; }
    events->texts = grown; grown[events->text_count++] = text;
    return session_lines(text, false, &events->lines, &events->count, &events->last);
}
static bool events_load(struct events *events, const struct session_head *head) {
    char directory[F_PATH], archive[F_PATH]; struct f_names names = {0}; bool done = true;
    if (f_path(directory, sizeof(directory), head->directory, "events") || f_path(archive, sizeof(archive), directory, "archive") || !session_real_directory(directory)) return true;
    if (session_real_directory(archive)) done = f_names_load(&names, archive, "events-");
    for (size_t i = 0; done && i < names.count; i++) {
        size_t length = strlen(names.names[i]);
        if (length > 6 && !strcmp(names.names[i] + length - 6, ".jsonl")) done = events_add(events, session_file(head->reading, archive, names.names[i]));
    }
    f_names_free(&names);
    return done && events_add(events, session_file(head->reading, directory, "events.jsonl"));
}
static void events_free(struct events *events) {
    for (size_t i = 0; i < events->text_count; i++) free(events->texts[i]);
    free(events->texts); free(events->lines);
}

/* --- counting them in order --- */

/* The activity event that comes next: it precedes the lowest event of the head. */
static struct session_activity_log *next_log(const struct session_head *head) {
    struct session_activity_log *next = NULL;
    for (size_t i = 0; i < head->log_count; i++) {
        struct session_activity_log *log = &head->logs[i];
        if (log->front < log->count && (!next || log->lines[log->front].before < next->lines[next->front].before)) next = log;
    }
    return next;
}
static int64_t passed(const struct session_head *head, const char *id) {
    for (size_t i = 0; i < head->log_count; i++) if (!strcmp(head->logs[i].id, id)) return head->logs[i].passed;
    return 0;
}
static int64_t larger(int64_t a, int64_t b) { return a > b ? a : b; }
/* Keeps what every session adds up to here, through which events. */
static void keep(struct session_head *head, int64_t sequence) {
    struct session **end = &head->before;
    for (const struct session *session = head->first; session; session = session->next) {
        if (!session->counted) continue;
        if (!(*end = malloc(sizeof(**end)))) { head->failed = true; return; }
        **end = *session; (*end)->next = NULL;
        (*end)->events = larger(session->events, sequence); (*end)->activities = larger(session->activities, passed(head, session->id));
        end = &(*end)->next;
    }
}
static bool timed(const struct session_event *event) {
    return event->kind != SESSION_NO_EVENT && event->kind != SESSION_SPAWN_FAILED && event->kind != SESSION_DECLARED;
}
/* The next line in the order that things happened, out of log when *activity is
 * true and else of the head's events. */
static const struct session_line *line_next(struct session_activity_log *log, const struct events *events, size_t *at, bool *activity) {
    *activity = log && (*at == events->count || log->lines[log->front].before <= events->lines[*at].sequence);
    return *activity ? &log->lines[log->front++] : &events->lines[(*at)++];
}
static struct session_event event_of(const struct session_line *line, const struct session_activity_log *log) {
    struct session_event event = session_event(line->text);
    if (log && (event.kind != SESSION_CHANGED || strcmp(event.id, log->id))) event.kind = SESSION_NO_EVENT;
    return event;
}
static void count_all(struct session_head *head, const struct events *events) {
    bool kept = head->reading->horizon < 0; size_t at = 0; int64_t sequence = 0; struct session_activity_log *log;
    while ((log = next_log(head)) || at < events->count) {
        bool activity; const struct session_line *line = line_next(log, events, &at, &activity); struct session_event event = event_of(line, activity ? log : NULL);
        if (!kept && timed(&event) && event.at >= head->reading->horizon) { keep(head, sequence); kept = true; }
        if (activity) log->passed = line->sequence; else sequence = line->sequence;
        if (event.kind != SESSION_NO_EVENT) session_count(head, &event, activity, line->sequence);
    }
    if (!kept) keep(head, larger(sequence, events->last));
}

static void branch_load(struct session_head *head) {
    char *text = session_file(head->reading, head->directory, "branch"); size_t length;
    if (text) text[strcspn(text, "\n")] = '\0';
    for (char *at = text; at && *at; at++) if ((unsigned char)*at < 32 || *at == 127) *at = '?';
    length = text ? strlen(text) : 0;
    if (length > 120) memcpy(text + 117, "...", 4);
    if (f_copy(head->branch, sizeof(head->branch), length ? text : "-")) head->failed = true;
    free(text);
}
bool session_head_load(struct session_head *head, struct session_reading *reading, const char *id) {
    char directory[F_PATH]; struct events events = {0}; bool done;
    *head = (struct session_head){.reading = reading};
    if (f_copy(head->id, sizeof(head->id), id) || f_format(head->directory, sizeof(head->directory), "%s/heads/%s", reading->project, id) ||
        f_path(directory, sizeof(directory), head->directory, "instances") || !session_real_directory(head->directory)) return true;
    branch_load(head);
    /* The activity logs are read before the checkpoints: a checkpoint is
     * written before its log is cut. */
    done = instance_logs(head, directory);
    for (size_t i = 0; done && i < head->log_count; i++) done = instance_checkpoint(head, directory, &head->logs[i]);
    done = done && events_load(&events, head);
    if (done) count_all(head, &events);
    events_free(&events);
    return done && !head->failed;
}
static void sessions_free(struct session *session) {
    while (session) { struct session *next = session->next; free(session); session = next; }
}
void session_head_free(struct session_head *head) {
    sessions_free(head->first); sessions_free(head->before);
    for (size_t i = 0; i < head->log_count; i++) { free(head->logs[i].text); free(head->logs[i].lines); }
    free(head->logs);
}
