#ifndef HYDRA_FLEET_SETTINGS_SETTINGS_H
#define HYDRA_FLEET_SETTINGS_SETTINGS_H

/* What is set, for the control centre's Settings screen, and the control
 * centre's own saved settings. Everything else the screen changes goes through
 * the command a user would type for it. */

/* "HYDRA_SETTINGS<TAB>1", then rows of a kind, a name and a value, then "END":
 * V a setting's value, L an entry of one that is a list, A an agent that can
 * do heads or steps, P whether the project is registered and its name. */
int settings_rows_command(int argc, char **argv);
/* <theme|motion|pull-requests> <value|default>: keeps a setting of the control
 * centre for the next time it opens. 2 for what it does not take. */
int settings_set_command(int argc, char **argv);
#endif
