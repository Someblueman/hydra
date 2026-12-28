#ifndef HYDRA_FLEET_SUPPORT_LOCALE_H
#define HYDRA_FLEET_SUPPORT_LOCALE_H
#include <stdbool.h>

/* Hydra's own work is done with LC_ALL=C: a plan is compiled and admitted in
 * the same environment, whoever asks. Agents and commands that it starts get
 * the locale of the caller back. */
bool f_locale_c(void);
/* Takes back f_locale_c; without one, nothing changes. */
bool f_locale_back(void);
#endif
