#ifndef HYDRA_FLEET_SESSIONS_SESSIONS_H
#define HYDRA_FLEET_SESSIONS_SESSIONS_H
#include "fleet/fleet.h"
#include "fleet/reports/reports.h"
#include "hydra_text.h"
#include <stdint.h>

/* Head sessions: what each instance of a head did, for the statistics, and the
 * records that keep it after the events behind it are gone.
 *
 * A session is one instance. It starts at lifecycle.started or
 * lifecycle.resumed and ends when it is torn down or superseded by a resume.
 * Time inside it is active or quiet where an adapter reported running or idle,
 * or where an observer was watching and inferred it from tmux output
 * (activity.changed); all other time is unobserved. Lifecycle events come from
 * the head's event log and its archives; activity events from each instance's
 * activity log, placed among them by head_next_sequence (older heads have them
 * in the head's log itself); watching from the coverage file (reports.h).
 *
 * Two records stand in for events:
 * - A summary, projects/<project>/sessions/<instance>, is what a finished
 *   session adds up to, written once the coverage of its time can no longer
 *   change. Its activity log is then removed.
 * - A checkpoint, heads/<head>/instances/<instance>/session-checkpoint, is what
 *   an open session's events up to a point add up to. Activity older than an
 *   hour is folded into it and removed from the activity log.
 * docs/CONTRACTS.md has their format and that of the rows. */

#define SESSION_TIME_MAX 4294967294LL
/* A time or a number of seconds that nobody knows. */
#define SESSION_UNKNOWN (-1)

enum session_state { SESSION_OPEN, SESSION_ENDED, SESSION_SUPERSEDED };
enum session_activity { SESSION_NOTHING, SESSION_ACTIVE, SESSION_QUIET };
/* An instance that the events of a head name. */
struct session {
    char id[64], profile[40], outcome[12];
    bool failed, headless; /* a failed spawn is no session */
    bool counted;    /* it is a session */
    bool summarised; /* its summary is what counts */
    bool damaged;    /* events are gone that nothing stands in for */
    bool dropped;    /* its start was lost, and its spawn had failed */
    bool finished;
    enum session_state state;
    int64_t started, ended, cursor;
    enum session_activity inferred, reported;
    int64_t active, quiet, unobserved, by_adapter;
    int64_t events, activities; /* the last of each that a checkpoint covers */
    struct session *next;
};
/* The four times as they are shown; SESSION_UNKNOWN for what nobody knows. */
struct session_times { int64_t active, quiet, unobserved, reported; const char *coverage; };

/* What the sessions of all heads of a project are read with. */
struct session_reading {
    int64_t now, horizon;      /* of maintenance: events since then stay */
    struct coverage coverage;
    bool coverage_damaged;
    char project[F_PATH];      /* the directory of its records */
    size_t largest;            /* files with more bytes are left out */
    bool oversized;            /* one was */
    size_t sessions, most;     /* counted, and how many are */
    bool full;                 /* there were more */
};
/* Reads the coverage. False when a directory or file is a link that must be
 * none; the coverage then counts as none. */
HYDRA_MUST_USE bool session_reading_open(struct session_reading *reading, const char *directory, int64_t now);
void session_reading_close(struct session_reading *reading);

/* One head. */
struct session_activity_log { char id[64], *text; struct session_line *lines; size_t count, front; int64_t passed; bool checkpoint; };
struct session_head {
    struct session_reading *reading;
    char id[64], directory[F_PATH], branch[124];
    struct session *first;
    /* As they were before the first event since the horizon, where maintenance
     * may put a checkpoint. NULL when every event is newer. */
    struct session *before;
    struct session_activity_log *logs; size_t log_count;
    bool failed; /* out of memory */
};
/* Reads a head and works out its sessions. False only without memory. */
HYDRA_MUST_USE bool session_head_load(struct session_head *head, struct session_reading *reading, const char *id);
void session_head_free(struct session_head *head);
struct session *session_of(struct session_head *head, const char *id);
struct session_times session_times(const struct session_reading *reading, const struct session *session);
/* Whether nobody can add to the coverage of the time before at. */
bool session_coverage_final(const struct session_reading *reading, int64_t at);

/* --- line.c: an event as the sessions see it --- */

struct session_line { const char *text; int64_t sequence, before; /* the head's event it precedes */ };
/* The lines of text, which it changes, that can matter; activity is true for an
 * activity log. *last is the highest number of any line. */
HYDRA_MUST_USE bool session_lines(char *text, bool activity, struct session_line **lines, size_t *count, int64_t *last);
enum session_kind {
    SESSION_NO_EVENT, SESSION_STARTED, SESSION_RESUMED, SESSION_SPAWN_FAILED, SESSION_TORN_DOWN,
    SESSION_DECLARED, SESSION_OBSERVED, SESSION_CHANGED
};
struct session_event {
    enum session_kind kind;
    char id[64], previous[64], profile[40], outcome[12];
    bool headless;
    enum session_activity activity;
    int64_t at, since;
};
/* SESSION_NO_EVENT for any other event, and for a torn or oversized line. */
struct session_event session_event(const char *line);

/* --- count.c: what events add up to --- */

/* Counts one event of the head's log or of an activity log. */
void session_count(struct session_head *head, const struct session_event *event, bool activity, int64_t sequence);
/* Counts the time up to at. */
void session_advance(const struct session_reading *reading, struct session *session, int64_t at);

/* --- records.c --- */

/* A regular file of a head, not a link and not too large, to free, or NULL. */
char *session_file(struct session_reading *reading, const char *directory, const char *name);
/* Whether something is a link, which nothing here follows. */
bool session_link(const char *path);
bool session_link_in(const char *directory, const char *name);
bool session_real_directory(const char *path);
/* text is changed. False for a damaged one. */
HYDRA_MUST_USE bool session_checkpoint_load(struct session_head *head, struct session *session, char *text);
HYDRA_MUST_USE bool session_checkpoint_save(const struct session *session, const char *directory);
bool session_summarised(const struct session_reading *reading, const char *id);
HYDRA_MUST_USE bool session_summary_save(const struct session_head *head, const struct session *session);
/* The row of the statistics; -1 for a summary that is damaged, else when the
 * session started, 0 when nobody knows. */
int64_t session_summary_row(struct session_reading *reading, const char *id, struct hydra_text *row);
void session_row(const struct session_head *head, const struct session *session, struct hydra_text *row);

/* --- rows.c, usage.c: the statistics' rows of a project --- */

/* The H and X rows of a project's sessions, newest first, and the K rows of what
 * their agents used, to free. NULL without memory. */
char *session_rows(const char *project, int64_t now, size_t *sessions);
void session_usage_rows(const char *project, const char *const *ids, size_t count, int64_t now, struct hydra_text *rows);

/* --- maintain.c --- */

/* Writes what is due of the summaries and checkpoints of one head, and removes
 * the activity they stand in for. False when it could not. */
HYDRA_MUST_USE bool sessions_maintain_head(const char *project, const char *head, int64_t now);
/* The same for a head whose session just ended or was superseded. What could not
 * be done is left to the next pass. */
void session_ended_maintain(const char *project, const char *head);
/* The same for the heads of a project that keep activity, at most every ten
 * minutes and for a few seconds; the next pass goes on where it stopped. */
HYDRA_MUST_USE bool sessions_maintain(const char *project, int64_t now);

/* hydra-fleet sessions rows [NOW] | maintain [NOW [HEAD]]: for the project of
 * the working directory. */
int sessions_command(int argc, char **argv);
#endif
