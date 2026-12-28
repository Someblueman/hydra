#ifndef HYDRA_FLEET_HEAD_HELPER_H
#define HYDRA_FLEET_HEAD_HELPER_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* Another program of Hydra, such as hydra-core: the one that the environment
 * variable names, else the one built or installed beside hydra. */
HYDRA_MUST_USE bool helper_find(const char *program, const char *variable, char path[F_PATH]);
#endif
