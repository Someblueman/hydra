#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/head/spawn.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void tell(const char *name, const char *value) { (void)setenv(name, value ? value : "", 1); }
static void become_hook(const char *file, const struct hook_about *about) {
    tell("HYDRA_SESSION", about->session); tell("HYDRA_WORKTREE", about->tree); tell("HYDRA_BRANCH", about->branch);
    tell("HYDRA_PROJECT_ID", about->project); tell("HYDRA_HEAD_ID", about->head); tell("HYDRA_INSTANCE_ID", about->instance);
    execlp("sh", "sh", file, (char *)NULL);
    _exit(127);
}
bool hook_run(const char *name, const struct hook_about *about) {
    struct settings found; char hooks[F_PATH], file[F_PATH]; pid_t pid;
    if (!settings_directory(&found, about->tree, about->repository) || f_path(hooks, sizeof(hooks), found.path, "hooks") || !f_record_file(hooks, name) || f_path(file, sizeof(file), hooks, name)) return false;
    if (!settings_trusted(&found)) { fprintf(stderr, "Warning: skipped untrusted repository hook '%s'\n", name); return false; }
    (void)fflush(stdout);
    if (!(pid = fork())) become_hook(file, about);
    while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    return pid > 0;
}
