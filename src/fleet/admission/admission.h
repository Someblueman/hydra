#ifndef HYDRA_FLEET_ADMISSION_ADMISSION_H
#define HYDRA_FLEET_ADMISSION_ADMISSION_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdint.h>
#include <time.h>

/* Who may run on this computer now. Every execution asks for a place; places
 * are given in the order they were asked for, within the limits of
 * HYDRA_HOME/admission/policy. A request is a file <id>.request of one line:
 * project state requested deadline sequence labels reason. Everything is read
 * and changed under the lock HYDRA_HOME/admission/lock, and every change is
 * one rename or unlink, so a process that dies leaves valid records. */
#define ADMISSION_TOKEN 161
#define ADMISSION_LABELS 2049
enum admission_state { ADMISSION_QUEUED, ADMISSION_RESERVED, ADMISSION_UNKNOWN, ADMISSION_RELEASED, ADMISSION_CANCELLED, ADMISSION_EXPIRED, ADMISSION_REFUSED, ADMISSION_STATES };
extern const char *const admission_state_names[ADMISSION_STATES];

struct admission_request {
    char id[ADMISSION_TOKEN], project[ADMISSION_TOKEN], reason[ADMISSION_TOKEN], labels[ADMISSION_LABELS];
    enum admission_state state;
    int64_t requested, deadline, sequence;
    time_t changed;
};
struct admission_policy { int64_t host_limit, project_limit, disk_floor_kb, queue_limit; char labels[ADMISSION_LABELS]; };
struct admission {
    char directory[F_PATH], lock[F_PATH];
    struct admission_policy policy;
    int64_t now, disk_free_kb;
    struct admission_request *requests; size_t count;
    int64_t reserved, queued, first, next; /* first: the lowest queued sequence, or 0 */
};

bool admission_token(const char *text);
/* From 0 to 12 digits' worth; -1 for anything else. */
int64_t admission_number(const char *text);
bool admission_labels(const char *text);

/* Takes the lock and reads the policy. False says in *problem what is wrong.
 * Close it in both cases. */
HYDRA_MUST_USE bool admission_open(struct admission *a, const char **problem);
void admission_close(struct admission *a);
/* Reads every request, ends those past their deadline and removes old finished
 * ones, but never the one called keep. False when a record is damaged. */
HYDRA_MUST_USE bool admission_scan(struct admission *a, const char *keep);
/* Reads one request; false when it is not there or damaged. */
HYDRA_MUST_USE bool admission_read(const struct admission *a, const char *id, struct admission_request *request);
bool admission_exists(const struct admission *a, const char *id);
HYDRA_MUST_USE bool admission_write(const struct admission *a, const struct admission_request *request);
/* The policy without the lock, only to show it. */
void admission_policy_now(struct admission_policy *policy);
HYDRA_MUST_USE bool admission_configure(const struct admission *a, const struct admission_policy *policy);
struct admission_request *admission_find(struct admission *a, const char *id);
/* Gives a queued request its place, or the reason why it still waits. */
HYDRA_MUST_USE bool admission_claim(struct admission *a, struct admission_request *request);

/* Gives back the place of an execution that is known to have ended. Says why
 * not when there is no such request, unless quietly. */
HYDRA_MUST_USE bool admission_give_back(const char *id, bool quietly);
/* The same when nobody can tell whether it ended: its place stays taken. */
HYDRA_MUST_USE bool admission_lose(const char *id);
/* For a command that runs an execution itself: asks for a place and waits for
 * it. 0, 128 and a signal that f_stopped names, or 125 after saying why not. */
HYDRA_MUST_USE int admission_take(const char *id, const char *project, const char *seconds, const char *labels);

/* --- owner.c: a command that runs an execution, with the settings of the
 * environment or of the task that the checkout is of --- */

struct admission_owner {
    char id[ADMISSION_TOKEN], project[ADMISSION_TOKEN], labels[ADMISSION_LABELS];
    char patience[16];                   /* seconds to wait for a place, and for the lock whenever it is needed */
};
/* False when the settings cannot be read. */
HYDRA_MUST_USE bool admission_bind(struct admission_owner *owner, const char *id, const char *project);
/* Binds and waits, as admission_take does. */
HYDRA_MUST_USE int admission_owner_take(struct admission_owner *owner, const char *id, const char *project);
/* Nothing of it runs any more. */
void admission_owner_leave(const struct admission_owner *owner);
/* Something may still run: the place stays taken, and hydra admission says so. */
void admission_owner_lose(const struct admission_owner *owner);
/* The same for one that is bound, with the JSON answer in a file. ended is false when nobody can tell
 * whether it did. */
HYDRA_MUST_USE int admission_owner_take_recorded(const struct admission_owner *owner, const char *file);
void admission_owner_end_recorded(const struct admission_owner *owner, bool ended, const char *file);

/* hydra admission; also `wait ID PROJECT SECONDS LABELS`, which waits for a place. */
int admission_command(int argc, char **argv);
#endif
