#ifndef HYDRA_FLEET_STATE_TRUST_H
#define HYDRA_FLEET_STATE_TRUST_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* A user trusts a repository's .hydra as it is: a digest of all its files is
 * kept outside the work tree (project_set_trusted in lib/project.sh, whose
 * project_config_hash gives the same digest). Any change ends the trust. */
HYDRA_MUST_USE bool f_project_trusted(const char *root);
#endif
