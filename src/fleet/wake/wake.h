#ifndef HYDRA_FLEET_WAKE_H
#define HYDRA_FLEET_WAKE_H
#include "fleet/fleet.h"
#include "fleet/support/json.h"
#include "hydra_text.h"

/* Wakes: agents that start because something happened outside Hydra.
 *
 * A wake is a directory <project>/wakes/<name>/ with
 *   wake.json            what the user set up
 *   status.json          the last check: checked_at, error (or null)
 *   lock                 held (fcntl) while events are taken in or started
 *   events/<digest>.json one event by the digest of its ID, with its state
 * Every source, the built-in GitHub one too, produces the events that
 * docs/wakes.md describes, one JSON object on a line. */
#define WAKE_NAME 48
#define WAKE_ID 200
#define WAKE_KIND 100
#define WAKE_AUTHOR 200
#define WAKE_TITLE 300
#define WAKE_URL 1000
#define WAKE_TEXT 16384
#define WAKE_DO 8192
#define WAKE_EVENTS 512
#define WAKE_BRANCH 80

/* What became of an event. known: there when the wake was made, so it never
 * starts an agent. replaced: a newer event about the same thing came first. */
#define WAKE_KNOWN "known"
#define WAKE_READY "ready"
#define WAKE_STARTED "started"
#define WAKE_FAILED "failed"
#define WAKE_DISMISSED "dismissed"
#define WAKE_REPLACED "replaced"

struct wake {
    char project[F_PATH], directory[F_PATH], name[WAKE_NAME + 1];
    json_object *config;
    int lock;
};
/* A refusal, printed as text or as JSON by wake_main. next may be NULL. */
struct wake_error { const char *code; char message[1024], next[256]; };
int wake_fail(struct wake_error *error, const char *code, const char *message, const char *next);

/* argv after "wake". Prints its own output; returns the exit status. */
int wake_main(int argc, char **argv);

/* --- wake_store.c: the records --- */
bool wake_name_ok(const char *name);
/* Finds the project of the working directory and moves to its checkout. */
int wake_project(char project[F_PATH], struct wake_error *error);
int wake_open(struct wake *wake, const char *project, const char *name, struct wake_error *error);
void wake_close(struct wake *wake);
int wake_create(const char *project, const char *name, json_object *config, struct wake_error *error);
/* The names of a project's wakes, sorted, as a JSON array. */
json_object *wake_names(const char *project);
/* Waits for the wake to be free; released by wake_close. */
int wake_lock(struct wake *wake, struct wake_error *error);
/* Every event record, oldest first. NULL when one cannot be read. */
json_object *wake_events(const struct wake *wake, struct wake_error *error);
bool wake_event_known(const struct wake *wake, const char *id);
int wake_event_save(const struct wake *wake, json_object *record);
int wake_status_save(const struct wake *wake, const char *problem);
json_object *wake_status(const struct wake *wake);
/* The first length digits of the digest of an event's ID, and a NUL. */
void wake_digest(const char *id, char *out, size_t length);

/* --- wake_event.c: the event format --- */
/* Reads events, one JSON object a line, into an array of valid ones. Why a
 * line was left out is added to problems, an array of strings. */
json_object *wake_parse(const char *text, json_object *problems);
/* A valid event as a new object with every member, or NULL with a reason. */
json_object *wake_event(json_object *input, const char **reason);
/* The first instruction of the agent that an event starts, or NULL. */
char *wake_prompt(json_object *config, json_object *record);

/* --- wake_github.c --- */
/* Whether kind is one of pull-requests, issues, all. */
bool wake_github_kind(const char *kind);
/* everyone: also what people outside the repository opened. */
json_object *wake_github(const char *kind, bool everyone, json_object *heads, json_object *problems, struct wake_error *error);

/* --- wake_run.c --- */
/* Asks the wake's source. NULL on failure; an empty array for one that is only sent events. */
json_object *wake_check(struct wake *wake, json_object *heads, json_object *problems, struct wake_error *error);
/* The project's active heads, as hydra list --json gives them. */
json_object *wake_heads(struct wake_error *error);
/* Takes events in, then starts agents within the limits. The result counts
 * new, ready and failed events and lists what started. */
json_object *wake_take(struct wake *wake, json_object *events, json_object *heads, bool known, struct wake_error *error);
/* Runs hydra with argv (argv[0] is set here); output may be NULL, else the
 * caller frees it. 0, or -1 with what it said. */
int wake_hydra(char *argv[], char **output, struct wake_error *error);
#endif
