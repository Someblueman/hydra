#ifndef HYDRA_FLEET_STATE_LOCKS_H
#define HYDRA_FLEET_STATE_LOCKS_H
#include "hydra_text.h"
#include <stdbool.h>

/* The named locks under HYDRA_HOME/locks, shared with lib/locks.sh: both
 * sides use the same directories, owner records and rules for breaking the
 * lock of a dead process, so a change here is a change there.
 *
 * f_lock tries for HYDRA_LOCK_RETRIES times 50 ms (100 times by default) and
 * returns false when the lock stays held or a stop was requested. The caller
 * releases it with f_unlock in the same process. */
HYDRA_MUST_USE bool f_lock(const char *name, const char *operation);
/* The same with another number of tries when HYDRA_LOCK_RETRIES gives none. */
HYDRA_MUST_USE bool f_lock_within(const char *name, const char *operation, long attempts);
/* The same with exactly so many tries, whatever HYDRA_LOCK_RETRIES says. */
HYDRA_MUST_USE bool f_lock_tries(const char *name, const char *operation, long attempts);
void f_unlock(const char *name);
/* The same for a lock directory elsewhere, whose parent exists. attempts are
 * 50 ms apart. */
HYDRA_MUST_USE bool f_lock_at(const char *path, const char *operation, long attempts);
void f_unlock_at(const char *path);
/* Whether a lock directory, or a record with the same pid and host files, is of
 * a process of this host that is gone. */
bool f_lock_stale(const char *path);
/* Removes such a lock, unless another process is doing it. */
HYDRA_MUST_USE bool f_lock_break(const char *path);
/* Whether pid, a decimal number, is a process that is gone for sure. One that
 * ended but was never reaped counts as gone; one that cannot be asked about
 * does not. */
bool f_process_ended(const char *pid);
#endif
