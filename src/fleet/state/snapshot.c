#define _XOPEN_SOURCE 700
#include "fleet/state/verify.h"
#include "fleet/support/caller.h"
#include "libhydra.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --native and --shell chose between two programs that wrote the snapshot.
 * There is one now, and scripts that say either go on working. */
static bool words(const struct f_caller *caller, int argc, char **argv) {
    static const char *const known[] = {"--native", "--shell", "--json", "-j", NULL};
    for (int i = 0; i < argc; i++) {
        size_t at = 0;
        while (known[at] && strcmp(argv[i], known[at])) at++;
        if (!known[at]) return f_say_no(caller, "invalid-arguments", "run: hydra snapshot [--json]", "unknown option: %s", argv[i]);
    }
    return true;
}
/* hydra_write_snapshot reads each record once and stops at the first that is
 * wrong; state_valid then names all of them. */
int snapshot_command(int argc, char **argv) {
    struct f_caller caller = {.command = "snapshot", .json = f_wants_json(argc, argv)}; char *reason = NULL; size_t length = 0; FILE *err; bool written;
    if (!words(&caller, argc, argv)) return 1;
    if (!(err = open_memstream(&reason, &length))) return 1;
    written = !hydra_write_snapshot(f_state_root(), stdout, err);
    if (fclose(err)) length = 0;
    if (!written && !ferror(stdout) && state_valid() && length) fputs(reason, stderr);
    free(reason);
    return written ? 0 : 1;
}
