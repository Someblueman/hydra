#ifndef HYDRA_FLEET_TRANSPORT_SERVER_H
#define HYDRA_FLEET_TRANSPORT_SERVER_H
#include "fleet/fleet.h"
#include <json-c/json.h>

/* Probe installed tmux version without allocating a terminal session. */
bool f_terminal_available(void);
/* Requests are borrowed; returned JSON belongs to the caller. */
json_object *f_handshake(void);
/* The handshake without what takes a process or a walk to find out: the
 * versions and the capabilities other than tmux. */
json_object *f_handshake_brief(void);
/* The heads of this host. brief leaves out the admission capacity and reads
 * the store in this process, starting Hydra only when that fails. */
json_object *f_listing(bool brief);
json_object *f_serve(json_object *request);
/* Internal shell boundary shared by ordinary and reconciled enrollment calls. */
json_object *f_run_hydra(char **argv, unsigned seconds);
#endif
