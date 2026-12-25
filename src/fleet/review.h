#ifndef HYDRA_REVIEW_H
#define HYDRA_REVIEW_H

#include "fleet/fleet.h"
#include "fleet/support/json.h"

json_object *review_cli(int argc, char **argv);
/* Emit exactly one shared 13-field projection, including error envelopes.
 * Returns the command status; no returned JSON remains to be emitted. */
int review_workflow_data_cli(int argc, char **argv);

#endif
