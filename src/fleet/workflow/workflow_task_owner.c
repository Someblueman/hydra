#define _XOPEN_SOURCE 700
#include "fleet/workflow/workflow_task.h"
#include "fleet/support/files.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* POSIX record locks are not inherited by forked workers, and end with the
 * process: there is no stale lock to delete, and no race about that. */
int wt_own(const char *run) {
    char path[F_PATH]; struct stat st; int fd = -1, owner = -1;
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    if (f_path(path, sizeof(path), run, "coordinator.lock")) return -1;
    fd = open(path, O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0022)) goto failed;
    owner = fcntl(fd, F_DUPFD, 64);
    if (owner < 0) goto failed;
    (void)close(fd); fd = -1;
    if (!fcntl(owner, F_SETLK, &lock) && !setenv("HYDRA_WORKFLOW_LOCKED_RUN", run, 1)) return 0;
failed:
    if (fd >= 0) (void)close(fd);
    if (owner >= 0) (void)close(owner);
    return -1;
}
