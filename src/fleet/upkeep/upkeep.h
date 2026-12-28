#ifndef HYDRA_FLEET_UPKEEP_UPKEEP_H
#define HYDRA_FLEET_UPKEEP_UPKEEP_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"

/* hydra doctor, which looks whether Hydra can work here, and hydra cleanup,
 * which removes what killed commands and closed terminals left behind. */
int doctor_command(int argc, char **argv);
int cleanup_command(int argc, char **argv);

/* --- how both report --- */

void say_ok(const char *format, ...) HYDRA_PRINTF(1, 2);
void say_note(const char *format, ...) HYDRA_PRINTF(1, 2);
void say_warning(const char *format, ...) HYDRA_PRINTF(1, 2);
void say_failure(const char *format, ...) HYDRA_PRINTF(1, 2);
/* What to do about the line before. */
void say_next(const char *format, ...) HYDRA_PRINTF(1, 2);

/* --- locks.c --- */

/* Locks whose owner is a dead process of this computer. */
HYDRA_MUST_USE bool locks_stale(struct f_names *paths);
/* Locks that name no owner and are older than a minute: whoever took them was
 * killed right then. No command removes one, as it cannot know that. */
HYDRA_MUST_USE bool locks_ownerless(struct f_names *paths);

/* --- permissions.c --- */

/* Looks for state that others could write to, which Hydra refuses to read,
 * in HYDRA_HOME and the repository's own records (or ""). With repair it first
 * takes that from the user's own files and directories; links are never
 * followed. False when some is left. */
HYDRA_MUST_USE bool state_private(const char *repository, bool repair);
#endif
