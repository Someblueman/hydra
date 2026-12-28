#ifndef HYDRA_FLEET_STATE_VERIFY_H
#define HYDRA_FLEET_STATE_VERIFY_H
#include <stdbool.h>

/* Reads every record of state v2, changes nothing and says on standard error
 * what is wrong. */
bool state_valid(void);
/* hydra state verify|backup|rollback. */
int state_command(int argc, char **argv);
/* hydra snapshot: every head of every project as one JSON document. */
int snapshot_command(int argc, char **argv);

/* Copies HYDRA_HOME/state to a new directory in HYDRA_HOME/backups and prints
 * where. */
int state_backup(void);
/* Puts the state of such a backup in the place of the current one, once every
 * writer has let go of it; until then, and when it fails, nothing changes. */
int state_rollback(const char *backup);
#endif
