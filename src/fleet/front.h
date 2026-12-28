#ifndef HYDRA_FLEET_FRONT_H
#define HYDRA_FLEET_FRONT_H
#include <stdbool.h>

/* What bin/hydra hands over with "hydra" as the first word: the command as the
 * user typed it. Answers help and refusals itself and returns false with their
 * status. Else finds the user's home and HYDRA_HOME, sets both for everything
 * that is started from here, and leaves the words of the command. */
bool front_words(int *argc, char ***argv, int *status);
#endif
