#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/state/records.h"
#include "fleet/state/trust.h"
#include "fleet/support/files.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* The directory of the user's or a repository's settings that comes first.
 * root is the repository or worktree it is in, "" for the user's own. */
static bool find_settings(const struct hook_about *about, char directory[F_PATH], const char **root) {
    const char *const roots[] = {about->tree, about->repository};
    for (size_t i = 0; i < sizeof(roots) / sizeof(*roots); i++)
        if (roots[i] && *roots[i] && f_record_directory(roots[i], ".hydra")) { *root = roots[i]; return !f_path(directory, F_PATH, roots[i], ".hydra"); }
    *root = "";
    return !f_copy(directory, F_PATH, f_home);
}
static void tell(const char *name, const char *value) { (void)setenv(name, value ? value : "", 1); }
static void become_hook(const char *file, const struct hook_about *about) {
    tell("HYDRA_SESSION", about->session); tell("HYDRA_WORKTREE", about->tree); tell("HYDRA_BRANCH", about->branch);
    tell("HYDRA_PROJECT_ID", about->project); tell("HYDRA_HEAD_ID", about->head); tell("HYDRA_INSTANCE_ID", about->instance);
    execlp("sh", "sh", file, (char *)NULL);
    _exit(127);
}
void hook_run(const char *name, const struct hook_about *about) {
    char directory[F_PATH], hooks[F_PATH], file[F_PATH]; const char *root; pid_t pid;
    if (!find_settings(about, directory, &root) || f_path(hooks, sizeof(hooks), directory, "hooks") || !f_record_file(hooks, name) || f_path(file, sizeof(file), hooks, name)) return;
    if (*root && !f_settings_trusted(root)) { fprintf(stderr, "Warning: skipped untrusted repository hook '%s'\n", name); return; }
    (void)fflush(stdout);
    if (!(pid = fork())) become_hook(file, about);
    while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}
