#include "fleet/head/helper.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* bin/hydra finds them the same way: a checkout has them in build, an
 * installation in ../libexec/hydra. */
bool helper_find(const char *program, const char *variable, char path[F_PATH]) {
    static const char *const places[] = {"build", "libexec/hydra"}; const char *set = getenv(variable); char root[F_PATH], *name;
    if (set && *set) return !f_copy(path, F_PATH, set) && !access(path, X_OK);
    for (int up = 0; up < 2; up++) {
        if (!up && f_copy(root, sizeof(root), f_hydra)) return false;
        if (!(name = strrchr(root, '/')) || name == root) return false;
        *name = '\0';
    }
    for (size_t i = 0; i < sizeof(places) / sizeof(*places); i++) if (!f_format(path, F_PATH, "%s/%s/%s", root, places[i], program) && !access(path, X_OK)) return true;
    return false;
}
