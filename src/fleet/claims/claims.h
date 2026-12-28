#ifndef HYDRA_FLEET_CLAIMS_H
#define HYDRA_FLEET_CLAIMS_H
/* claim list [--json]: the claims of the project on paths. Claims whose time
 * is over are deleted first, as lib/parallel.sh does. */
int claim_list_command(int argc, char **argv);
#endif
