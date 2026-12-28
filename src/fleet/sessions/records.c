#include "fleet/sessions/sessions.h"
#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

bool session_link(const char *path) { struct stat info; return !lstat(path, &info) && S_ISLNK(info.st_mode); }
bool session_link_in(const char *directory, const char *name) { char path[F_PATH]; return f_path(path, sizeof(path), directory, name) || session_link(path); }
bool session_real_directory(const char *path) { struct stat info; return !lstat(path, &info) && S_ISDIR(info.st_mode); }
char *session_file(struct session_reading *reading, const char *directory, const char *name) {
    char path[F_PATH]; struct stat info;
    if (f_path(path, sizeof(path), directory, name) || lstat(path, &info) || !S_ISREG(info.st_mode)) return NULL;
    if ((uint64_t)info.st_size > reading->largest) { reading->oversized = true; return NULL; }
    /* It may be growing. */
    return f_read(path, (size_t)info.st_size + 65536);
}

/* A value as records and rows show it. */
static void add_number(struct hydra_text *text, const char *before, int64_t value) {
    if (value == SESSION_UNKNOWN) hydra_text_format(text, "%s-", before); else hydra_text_format(text, "%s%" PRId64, before, value);
}
static const char *or_dash(const char *value) { return *value ? value : "-"; }
static const char *const states[] = {"open", "ended", "superseded", NULL}, *const activities[] = {"-", "active", "quiet", NULL},
    *const terminals[] = {"interactive", "headless", NULL}, *const outcomes[] = {"-", "done", "failed", "blocked", "abandoned", "canceled", NULL},
    *const coverages[] = {"observed", "unobserved", "unknown", NULL}, *const flags[] = {"0", "1", NULL};
/* The place of a word in a list, or -1. */
static int place(const char *const words[], const char *value) {
    for (int i = 0; words[i]; i++) if (!strcmp(words[i], value)) return i;
    return -1;
}
static bool time_known_or_not(const char *text) { return !strcmp(text, "-") || event_number(text, SESSION_TIME_MAX) >= 0; }
static int64_t time_read(const char *text) { return strcmp(text, "-") ? event_number(text, SESSION_TIME_MAX) : SESSION_UNKNOWN; }
static bool profile_valid(const char *text) {
    static const char safe[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";
    return *text && !text[strspn(text, safe)] && strlen(text) < 40;
}

/* --- checkpoints ---
 * HYDRA_SESSION_CHECKPOINT 2 EVENTS
 * I ID STARTED ENDED STATE FINISHED PROFILE TERMINAL OUTCOME CURSOR INFERRED
 *   REPORTED ACTIVE QUIET UNOBSERVED BY-ADAPTER DROPPED EVENTS ACTIVITIES
 * Z 1 */

#define CHECKPOINT "HYDRA_SESSION_CHECKPOINT\t2\t"
enum field { F_KIND, F_ID, F_STARTED, F_ENDED, F_STATE, F_FINISHED, F_PROFILE, F_TERMINAL, F_OUTCOME, F_CURSOR, F_INFERRED, F_REPORTED, F_ACTIVE, F_QUIET, F_UNOBSERVED, F_BY_ADAPTER, F_DROPPED, F_EVENTS, F_ACTIVITIES, FIELDS };
static size_t split(char *line, char *fields[], size_t most) {
    size_t count = 0;
    for (char *at = line; at; count++) {
        char *end = strchr(at, '\t');
        if (count < most) fields[count] = at;
        if (end) *end++ = '\0';
        at = end;
    }
    return count;
}
static bool fields_valid(char *const f[], const char *id) {
    for (int i = F_ACTIVE; i <= F_BY_ADAPTER; i++) if (event_number(f[i], SESSION_TIME_MAX) < 0) return false;
    if (strcmp(f[F_KIND], "I") || strcmp(f[F_ID], id) || !time_known_or_not(f[F_STARTED]) || !time_known_or_not(f[F_ENDED])) return false;
    if (place(states, f[F_STATE]) < 0 || place(flags, f[F_FINISHED]) < 0 || place(terminals, f[F_TERMINAL]) < 0 || place(outcomes, f[F_OUTCOME]) < 0) return false;
    if (place(activities, f[F_INFERRED]) < 0 || place(activities, f[F_REPORTED]) < 0 || place(flags, f[F_DROPPED]) < 0) return false;
    return event_number(f[F_CURSOR], SESSION_TIME_MAX) >= 0 && event_number(f[F_EVENTS], SESSION_TIME_MAX) >= 0 && event_number(f[F_ACTIVITIES], SESSION_TIME_MAX) >= 0;
}
static void fields_take(struct session *session, char *const f[]) {
    session->started = time_read(f[F_STARTED]); session->ended = time_read(f[F_ENDED]); session->cursor = time_read(f[F_CURSOR]);
    session->state = (enum session_state)place(states, f[F_STATE]); session->finished = place(flags, f[F_FINISHED]) == 1; session->dropped = place(flags, f[F_DROPPED]) == 1;
    session->headless = place(terminals, f[F_TERMINAL]) == 1;
    session->inferred = (enum session_activity)place(activities, f[F_INFERRED]); session->reported = (enum session_activity)place(activities, f[F_REPORTED]);
    session->active = time_read(f[F_ACTIVE]); session->quiet = time_read(f[F_QUIET]); session->unobserved = time_read(f[F_UNOBSERVED]); session->by_adapter = time_read(f[F_BY_ADAPTER]);
    session->events = time_read(f[F_EVENTS]); session->activities = time_read(f[F_ACTIVITIES]);
    if (!profile_valid(f[F_PROFILE]) || !strcmp(f[F_PROFILE], "-") || f_copy(session->profile, sizeof(session->profile), f[F_PROFILE])) session->profile[0] = '\0';
    if (!strcmp(f[F_OUTCOME], "-") || f_copy(session->outcome, sizeof(session->outcome), f[F_OUTCOME])) session->outcome[0] = '\0';
}
bool session_checkpoint_load(struct session_head *head, struct session *session, char *text) {
    struct session_reading *reading = head->reading; char *fields[FIELDS], *row = strchr(text, '\n'), *end = row ? strchr(row + 1, '\n') : NULL;
    if (!end || strncmp(text, CHECKPOINT, strlen(CHECKPOINT)) || strcmp(end, "\nZ\t1\n")) return false;
    *row++ = '\0'; *end = '\0';
    if (event_number(text + strlen(CHECKPOINT), SESSION_TIME_MAX) < 0 || split(row, fields, FIELDS) != FIELDS || !fields_valid(fields, session->id)) return false;
    if (reading->sessions >= reading->most) { reading->full = true; return true; }
    reading->sessions++; session->counted = true;
    fields_take(session, fields);
    return true;
}
static bool save(const char *directory, const char *name, struct hydra_text *text) {
    char path[F_PATH], *made = hydra_text_take(text); bool done;
    done = made && !f_path(path, sizeof(path), directory, name) && !f_write(path, made, strlen(made), true);
    free(made);
    return done;
}
bool session_checkpoint_save(const struct session *session, const char *directory) {
    struct hydra_text text = {0};
    hydra_text_format(&text, CHECKPOINT "%" PRId64 "\nI\t%s", session->events, session->id);
    add_number(&text, "\t", session->started); add_number(&text, "\t", session->ended);
    hydra_text_format(&text, "\t%s\t%d\t%s\t%s\t%s\t%" PRId64 "\t%s\t%s", states[session->state], session->finished, or_dash(session->profile), terminals[session->headless],
        or_dash(session->outcome), session->cursor, activities[session->inferred], activities[session->reported]);
    hydra_text_format(&text, "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%d\t%" PRId64 "\t%" PRId64 "\nZ\t1\n", session->active, session->quiet, session->unobserved,
        session->by_adapter, session->dropped, session->events, session->activities);
    return save(directory, "session-checkpoint", &text);
}

/* --- summaries: HYDRA_SESSION_SUMMARY 1, then a line KEY VALUE for each --- */

#define SUMMARY "HYDRA_SESSION_SUMMARY\t1\n"
enum key { K_HEAD, K_INSTANCE, K_BRANCH, K_PROFILE, K_TERMINAL, K_STATE, K_STARTED, K_ENDED, K_OUTCOME, K_ACTIVE, K_QUIET, K_UNOBSERVED, K_REPORTED, K_COVERAGE, K_SUMMARISED, KEYS };
static const char *const keys[] = {"head", "instance", "branch", "profile", "terminal", "state", "started", "ended", "outcome", "active", "quiet", "unobserved", "reported", "coverage", "summarised", NULL};
bool session_summarised(const struct session_reading *reading, const char *id) {
    char path[F_PATH]; struct stat info;
    return !f_format(path, sizeof(path), "%s/sessions/%s", reading->project, id) && !lstat(path, &info) && S_ISREG(info.st_mode);
}
bool session_summary_save(const struct session_head *head, const struct session *session) {
    struct session_times times = session_times(head->reading, session); struct hydra_text text = {0}; char directory[F_PATH];
    if (f_path(directory, sizeof(directory), head->reading->project, "sessions")) return false;
    hydra_text_format(&text, SUMMARY "head\t%s\ninstance\t%s\nbranch\t%s\nprofile\t%s\nterminal\t%s\nstate\t%s\n", head->id, session->id, head->branch, or_dash(session->profile),
        terminals[session->headless], states[session->state]);
    add_number(&text, "started\t", session->started); add_number(&text, "\nended\t", session->ended);
    hydra_text_format(&text, "\noutcome\t%s\n", or_dash(session->outcome));
    add_number(&text, "active\t", times.active); add_number(&text, "\nquiet\t", times.quiet); add_number(&text, "\nunobserved\t", times.unobserved); add_number(&text, "\nreported\t", times.reported);
    hydra_text_format(&text, "\ncoverage\t%s\nsummarised\t%" PRId64 "\n", times.coverage, head->reading->now);
    return save(directory, session->id, &text);
}
/* Each key once; one that a later release adds is passed over. */
static bool summary_split(char *text, const char *values[KEYS]) {
    size_t lines = 0;
    if (strncmp(text, SUMMARY, strlen(SUMMARY))) return false;
    for (char *line = text + strlen(SUMMARY), *end; *line; line = end) {
        char *tab; int at;
        end = line + strcspn(line, "\n"); if (*end) *end++ = '\0';
        if (++lines > 32 || !(tab = strchr(line, '\t')) || strchr(tab + 1, '\t')) return false;
        *tab = '\0';
        if ((at = place(keys, line)) < 0) continue;
        if (values[at]) return false;
        values[at] = tab + 1;
    }
    return true;
}
static bool branch_valid(const char *branch) {
    for (const char *at = branch; *at; at++) if ((unsigned char)*at < 32 || *at == 127) return false;
    return *branch && strlen(branch) <= 120;
}
static bool summary_valid(const char *const v[KEYS], const char *id) {
    static const enum key times[] = {K_STARTED, K_ACTIVE, K_QUIET, K_UNOBSERVED, K_REPORTED};
    for (int i = 0; i < KEYS; i++) if (!v[i]) return false;
    for (size_t i = 0; i < sizeof(times) / sizeof(times[0]); i++) if (!time_known_or_not(v[times[i]])) return false;
    return !strcmp(v[K_INSTANCE], id) && f_valid_id(v[K_HEAD], "head_") && branch_valid(v[K_BRANCH]) && profile_valid(v[K_PROFILE]) && place(terminals, v[K_TERMINAL]) >= 0 &&
        place(states, v[K_STATE]) > 0 && event_number(v[K_ENDED], SESSION_TIME_MAX) >= 0 && place(outcomes, v[K_OUTCOME]) >= 0 && place(coverages, v[K_COVERAGE]) >= 0 &&
        event_number(v[K_SUMMARISED], SESSION_TIME_MAX) >= 0;
}
int64_t session_summary_row(struct session_reading *reading, const char *id, struct hydra_text *row) {
    const char *v[KEYS] = {NULL}; char directory[F_PATH], *text; int64_t started = SESSION_UNKNOWN;
    text = f_path(directory, sizeof(directory), reading->project, "sessions") ? NULL : session_file(reading, directory, id);
    if (text && summary_split(text, v) && summary_valid(v, id)) {
        hydra_text_format(row, "H\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", v[K_HEAD], id, v[K_BRANCH], v[K_PROFILE], v[K_TERMINAL], v[K_STATE], v[K_STARTED], v[K_ENDED],
            v[K_OUTCOME], v[K_ACTIVE], v[K_QUIET], v[K_UNOBSERVED], v[K_REPORTED]);
        started = strcmp(v[K_STARTED], "-") ? event_number(v[K_STARTED], SESSION_TIME_MAX) : 0;
    }
    free(text);
    return started;
}
void session_row(const struct session_head *head, const struct session *session, struct hydra_text *row) {
    struct session_times times = session_times(head->reading, session);
    hydra_text_format(row, "H\t%s\t%s\t%s\t%s\t%s\t%s", head->id, session->id, head->branch, or_dash(session->profile), terminals[session->headless], states[session->state]);
    add_number(row, "\t", session->started); add_number(row, "\t", session->ended); hydra_text_format(row, "\t%s", or_dash(session->outcome));
    add_number(row, "\t", times.active); add_number(row, "\t", times.quiet); add_number(row, "\t", times.unobserved); add_number(row, "\t", times.reported);
    hydra_text_add(row, "\n");
}
