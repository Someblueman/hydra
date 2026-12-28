/* Test-only: the bundle that a merge saves, asked for directly.
 * Usage: fixture-bundle WORKTREE COMMIT MERGED FILE REF */
#include "fleet/land/merge.h"
#include <stdio.h>
const char *f_home, *f_hydra;

int main(int argc, char **argv) {
    if (argc == 6) return archive_bundle(argv[1], argv[2], argv[3], argv[4], argv[5]) ? 0 : 1;
    fprintf(stderr, "usage: fixture-bundle WORKTREE COMMIT MERGED FILE REF\n");
    return 2;
}
