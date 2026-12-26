#ifndef HYDRA_FLEET_TRANSPORT_WAITING_H
#define HYDRA_FLEET_TRANSPORT_WAITING_H
#include "fleet/support/json.h"

/* What the agent of a running head on this host waits for:
 * {"kind", "since", "detail", "id", "reply"}, or NULL when it waits for nothing. head is a
 * snapshot row. Reads the record of lib/agent_hooks.sh as
 * lifecycle_load_waiting (lib/lifecycle.sh) does. Caller-owned. */
json_object *f_head_waiting(json_object *head);
#endif
