#ifndef HYDRA_FLEET_STATE_TRUST_H
#define HYDRA_FLEET_STATE_TRUST_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* A user trusts a repository's .hydra as it is: a digest of all its files is
 * kept outside the work tree (project_set_trusted in lib/project.sh, whose
 * project_config_hash gives the same digest). Any change ends the trust. */
#define F_CONFIG_DIGEST 80
/* That digest now, "none" without a .hydra; false when it cannot be made, as
 * with a link in there. */
HYDRA_MUST_USE bool f_project_digest(const char *root, char digest[F_CONFIG_DIGEST]);
HYDRA_MUST_USE bool f_project_trusted(const char *root);
/* Whether what the .hydra of a checkout says may run: it is trusted, or the
 * checkout is in HYDRA_HOME, where only Hydra puts some, such as those of plans
 * that another computer sent. */
bool f_settings_trusted(const char *root);
#endif
