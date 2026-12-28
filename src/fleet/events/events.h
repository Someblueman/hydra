#ifndef HYDRA_FLEET_EVENTS_EVENTS_H
#define HYDRA_FLEET_EVENTS_EVENTS_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdint.h>

/* The events of a head: one JSON object per line, each with a sequence number
 * one above the line before it. Two kinds of log have this form:
 *   heads/<head>/events/events.jsonl                    lifecycle events
 *   heads/<head>/instances/<instance>/activity.jsonl    activity events
 * Beside a log, <log>.next-sequence holds the number after its last event, so
 * that numbering goes on when the log is emptied. Whoever changes a log holds
 * the head's event lock. */
#define EVENT_LINE_MAX 32768U    /* src/libhydra.c has the same limit */
#define EVENT_SEQUENCE_MAX 4294967294LL

struct event_line { const char *text; size_t length; int64_t sequence; };
struct event_log { char *bytes; size_t size; struct event_line *lines; size_t count; };
/* Which head's events, and where they are. */
struct event_stream { char project[64], head[64], directory[F_PATH], file[F_PATH], lock[160]; };

/* False for ids that are none or a path that is too long. */
HYDRA_MUST_USE bool event_stream_of(struct event_stream *stream, const char *project, const char *head);
/* The lock of the head's logs; false when another process keeps it. */
HYDRA_MUST_USE bool event_lock(const struct event_stream *stream, const char *operation);
void event_unlock(const struct event_stream *stream);

/* The sequence number of an event line; 0 when it is not a valid event. */
int64_t event_sequence(const char *line, size_t length);
/* The number of a decimal text from 0 to most; -1 for anything else. */
int64_t event_number(const char *text, int64_t most);

/* Reads a log. False when it cannot be read or a line is damaged; why is then
 * said on standard error, unless quiet, and the log holds the lines before the
 * damaged one. Free with event_log_free in every case. */
HYDRA_MUST_USE bool event_log_read(struct event_log *log, const char *file, bool quiet);
void event_log_free(struct event_log *log);
/* Whether every event belongs to the head. */
bool event_log_matches(const struct event_log *log, const struct event_stream *stream);
/* Replaces the log by the lines from first on. next_sequence is saved first:
 * a stop between the two leaves the whole log. */
HYDRA_MUST_USE bool event_log_keep_from(const struct event_log *log, const char *file, size_t first);
/* The number the next event of the log gets, or -1. An empty log goes on from
 * its cursor; without one it starts at 1 only when nothing was archived. */
int64_t event_next_sequence(const char *file);
HYDRA_MUST_USE bool event_cursor_save(const char *file, int64_t next);

/* What to append. extra is put after the sequence number: "" or
 * ",\"name\":value". */
struct event_new { const char *instance, *type, *actor_kind, *actor, *payload, *extra; };
/* Appends an event and gives its id. The caller holds the lock. */
HYDRA_MUST_USE bool event_append(const struct event_stream *stream, const char *file, const struct event_new *event, char id[32]);

/* Takes the lock, records the event of a head and tells the user of it when
 * their notifications say so. id may be NULL. */
HYDRA_MUST_USE bool event_record(const struct event_stream *stream, const struct event_new *event, char id[32]);
/* The same for activity.changed in the log of an instance; nobody is told. */
HYDRA_MUST_USE bool event_record_activity(const struct event_stream *stream, const char *instance, const char *payload, char id[32]);
void event_announce(const struct event_stream *stream, const char *type, const char *payload);

/* How much of a log stays, and how much is archived for how long. */
struct event_limits { int64_t keep_events, archives, archive_bytes, archive_seconds; bool dry_run; };
/* Moves the events before the last keep_events into an archive and removes
 * archives that expired. Prints what it did. The caller holds the lock. */
HYDRA_MUST_USE bool event_retain(const struct event_stream *stream, const struct event_limits *limits);

/* Removes the events of a log up to a number, which another record now stands
 * for; a log without events goes. The caller holds the lock. */
HYDRA_MUST_USE bool event_drop(const char *file, int64_t through);

/* hydra events, and what tests and agents' hooks ask for. */
int events_command(int argc, char **argv);
int event_command(int argc, char **argv);
/* hydra notify */
int notify_command(int argc, char **argv);
#endif
