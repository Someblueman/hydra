#define _XOPEN_SOURCE 700
#include "fleet/land/land.h"
#include "fleet/support/files.h"
#include <string.h>

/* The branch of an epic goes into the epic it is a part of, or into the user's
 * checkout. */

bool landing_make(struct landing *landing, const char *branch, const char *commit, const char *target, const char *into) {
    landing->subject.by.command = "land";
    if (!subject_load(&landing->subject, branch)) return false;
    return (!f_copy(landing->commit, COMMIT, commit) && !f_copy(landing->target, F_PATH, target) && !f_copy(landing->into, sizeof(landing->into), into)) || f_say_failed(&landing->subject.by);
}
/* 1 when it merged, 0 when the target had it already, -1 when neither. record,
 * unless NULL, is where the landing is saved. */
static int land_held(struct landing *landing, const char *record) {
    int status = -1;
    if (!land_lock(&landing->subject)) return -1;
    if (land_possible(landing)) status = has_commit(landing->target, landing->commit) ? 0 : land_merge(landing) ? 1 : -1;
    if (status >= 0 && record) land_record(landing, record);
    land_unlock(&landing->subject);
    return status;
}
bool land_inner_epic(struct landing *landing) { return land_possible(landing) && land_held(landing, NULL) >= 0; }
static void say_landed(const struct landing *landing, const char *id, bool merged) {
    char now[COMMIT];
    if (!commit_of(landing->target, "HEAD", now)) *now = '\0';
    if (merged) printf("Landed the epic %s into %s: merge commit %.12s. Nothing was pushed.\n", id, landing->into, now);
    else printf("The epic %s is already merged: %s contains its commit %.12s. Nothing was changed there.\n", id, landing->into, landing->commit);
}
bool land_epic(struct landing *landing, const struct land_epic *how) {
    int status;
    if (!land_possible(landing)) return false;
    /* As for one plan's result, no lock is held while the question is open. */
    if (!has_commit(landing->target, landing->commit) && !land_confirmed(landing, "the results of the epic")) return false;
    if ((status = land_held(landing, *how->open ? NULL : how->records)) < 0) return false;
    say_landed(landing, how->id, status > 0);
    if (*how->open) printf("It goes on with: %s\n", how->open); else head_retire(&landing->subject, how->keep);
    return true;
}
