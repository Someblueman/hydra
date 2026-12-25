#include "fleet/support/files.h"
#include <stdlib.h>

/* The shell and the TUI follow the same variable (lib/state_v2.sh). A path
 * too long for the buffer names no directory. */
const char *f_state_root(void) {
    static char path[F_PATH]; const char *root = getenv("HYDRA_STATE_V2_ROOT");
    if (root && *root ? f_copy(path, sizeof(path), root) : f_path(path, sizeof(path), f_home, "state/v2")) path[0] = '\0';
    return path;
}
