#include "fleet/transport/shared.h"
#include "fleet/revocation/revocation.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* A master in constant use would never log in again. After this long it is
 * replaced, so a changed host key, SSH configuration or login is noticed. */
#define SHARED_MAX_SECONDS 3600
/* OpenSSH binds a temporary name, the path and 17 more characters. */
#define SOCKET_SUFFIX 17U

/* OpenSSH expands % and ${} in a control path and splits it at blanks. */
static bool path_usable(const char *path) {
    return path[0] == '/' && !strpbrk(path, "%$\"'\\ \t\n") &&
        strlen(path) + SOCKET_SUFFIX < sizeof(((struct sockaddr_un *)0)->sun_path);
}
static bool private_directory(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISDIR(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 0022);
}
/* Named by what the connection depends on: an alias that is pointed at
 * another destination never finds the master of the previous one. */
static int shared_path(const struct f_remote *remote, char path[F_PATH]) {
    const char *const parts[] = {remote->name, remote->target, remote->principal, remote->ssh_config};
    struct f_sha256 hash; char digest[65], directory[F_PATH]; size_t i;
    f_sha256_init(&hash);
    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) f_sha256_update(&hash, parts[i], strlen(parts[i]) + 1);
    f_sha256_final(&hash, digest); digest[24] = '\0';
    if (f_path(directory, sizeof(directory), f_home, "fleet/sockets") || f_path(path, F_PATH, directory, digest) || !path_usable(path)) return -1;
    return f_mkdirs(directory) || !private_directory(directory) ? -1 : 0;
}
static int beside(char out[F_PATH], const char *path, const char *suffix) {
    return f_format(out, F_PATH, "%s%s", path, suffix);
}
/* True when a master listens at path. A socket that a killed master left
 * behind refuses the connection. */
static bool listening(const char *path) {
    struct sockaddr_un address; int fd = socket(AF_UNIX, SOCK_STREAM, 0); bool live;
    if (fd < 0) return false;
    memset(&address, 0, sizeof(address)); address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path) + 1);
    live = !connect(fd, (struct sockaddr *)&address, sizeof(address));
    close(fd); return live;
}
static void stop_master(const char *path) {
    struct f_capture cap = {0}; char key[F_PATH];
    char *argv[] = {"ssh", "-F", "/dev/null", "-S", (char *)path, "-O", "stop", "hydra", NULL};
    if (listening(path)) (void)f_run(argv, NULL, 0, 3, &cap);
    f_capture_free(&cap); unlink(path);
    if (!beside(key, path, ".key")) unlink(key);
}
/* The key record is written when a master has logged in, so its age is the
 * master's. A master without one was interrupted while it was set up. */
static bool current(const char *path) {
    char key[F_PATH]; struct stat st; time_t now = time(NULL);
    return !beside(key, path, ".key") && !lstat(key, &st) && S_ISREG(st.st_mode) &&
        now >= st.st_mtime && now - st.st_mtime < SHARED_MAX_SECONDS;
}
static int take_lock(const char *path) {
    char name[F_PATH]; int fd;
    if (beside(name, path, ".lock") || (fd = open(name, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600)) < 0) return -1;
    if (!flock(fd, LOCK_EX | LOCK_NB)) return fd;
    close(fd); return -1;
}
static void read_peer(struct f_shared *shared) {
    char key[F_PATH], *peer = beside(key, shared->path, ".key") ? NULL : f_read(key, sizeof(shared->peer) - 1);
    if (peer) (void)f_copy(shared->peer, sizeof(shared->peer), peer);
    free(peer);
}
void f_shared_begin(const struct f_remote *remote, bool may_open, struct f_shared *shared) {
    shared->mode = F_SHARED_NONE; shared->lock = -1; shared->path[0] = shared->peer[0] = '\0';
    if (!remote->share || shared_path(remote, shared->path)) return;
    /* Another call holds the lock while it opens the master: use the master
     * if it is there already, else log in without waiting for it. */
    if (may_open) shared->lock = take_lock(shared->path);
    if (shared->lock < 0 || current(shared->path)) {
        read_peer(shared);
        if (listening(shared->path)) shared->mode = F_SHARED_USE;
    }
    if (shared->lock >= 0 && shared->mode == F_SHARED_NONE) {
        stop_master(shared->path); shared->mode = F_SHARED_OPEN; return;
    }
    if (shared->lock >= 0) close(shared->lock);
    shared->lock = -1;
}
static void record_master(const struct f_remote *remote, const char *path, const struct f_capture *cap) {
    char key[F_PATH], *peer = f_peer_from_log(cap->log);
    /* A revocation made while the master was logging in found nothing to stop. */
    if (!peer || beside(key, path, ".key") || f_write(key, peer, strlen(peer), true) || revocation_blocked("transport", remote->name)) stop_master(path);
    free(peer);
}
void f_shared_end(const struct f_remote *remote, struct f_shared *shared, const struct f_capture *cap) {
    if (shared->mode != F_SHARED_NONE && cap->timeout) stop_master(shared->path);
    else if (shared->mode == F_SHARED_OPEN && listening(shared->path)) record_master(remote, shared->path, cap);
    if (shared->lock >= 0) close(shared->lock);
    shared->lock = -1; shared->mode = F_SHARED_NONE;
}
void f_shared_close(const struct f_remote *remote) {
    char path[F_PATH];
    if (!shared_path(remote, path)) stop_master(path);
}
