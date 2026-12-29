#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define RETRY_MS 50L
static const char *const lock_files[] = {"pid", "host", "created_at", "operation", "head_id", "run_id", ".claim", NULL};

static bool lock_path(char path[F_PATH], const char *name) {
    return strchr(name, '/') == NULL && !f_format(path, F_PATH, "%s/locks/%s.lock", f_home, name);
}
static bool this_host(char host[256]) {
    if (gethostname(host, 256)) return false;
    host[255] = '\0';
    return true;
}
/* Creates a file of the lock; false when it exists. */
static bool put(const char *directory, const char *name, const char *text) {
    char path[F_PATH]; int fd; bool written;
    if (f_path(path, sizeof(path), directory, name) || (fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0) return false;
    written = !f_write_all(fd, text, strlen(text));
    return !close(fd) && written;
}
static void empty(const char *directory) {
    char path[F_PATH];
    for (size_t i = 0; lock_files[i]; i++) if (!f_path(path, sizeof(path), directory, lock_files[i])) (void)unlink(path);
    (void)rmdir(directory);
}
static bool owner_written(const char *path, const char *operation) {
    char host[256], owner[300], pid[32], created[32], what[512];
    return this_host(host) && !f_format(owner, sizeof(owner), "%s\n", host) && !f_format(pid, sizeof(pid), "%ld\n", (long)getpid()) &&
        !f_format(created, sizeof(created), "%lld\n", (long long)time(NULL)) && !f_format(what, sizeof(what), "%s\n", operation) &&
        put(path, "pid", pid) && put(path, "host", owner) && put(path, "created_at", created) && put(path, "operation", what);
}
/* The directory is the lock. The claim file decides between this process and
 * the shell of an earlier release whose mkdir wrongly reported success; without it the directory is left to its owner. No signal comes
 * between the two and the owner record: a lock without an owner is never
 * broken. */
static bool take(const char *path, const char *operation) {
    sigset_t held, before; bool taken = false;
    sigemptyset(&held); sigaddset(&held, SIGHUP); sigaddset(&held, SIGINT); sigaddset(&held, SIGTERM);
    sigprocmask(SIG_BLOCK, &held, &before);
    if (!mkdir(path, 0700) && put(path, ".claim", "")) {
        taken = owner_written(path, operation);
        if (!taken) empty(path);
    }
    sigprocmask(SIG_SETMASK, &before, NULL);
    return taken;
}

/* A process that ended but was never reaped still answers kill. */
static bool zombie(const char *pid) {
    char *argv[] = {(char *)"ps", (char *)"-o", (char *)"stat=", (char *)"-p", (char *)pid, NULL};
    struct f_capture cap = {0};
    bool ended = !f_run(argv, NULL, 0, 5, &cap) && cap.out && strchr(cap.out, 'Z');
    f_capture_free(&cap);
    return ended;
}
static bool number(const char *text) { return *text && strspn(text, "0123456789") == strlen(text); }
bool f_process_ended(const char *pid) {
    long value;
    if (!number(pid)) return false;
    errno = 0; value = strtol(pid, NULL, 10);
    if (errno || value < 1 || (long)(pid_t)value != value) return false;
    if (kill((pid_t)value, 0)) return errno == ESRCH;
    return zombie(pid);
}
/* Only a lock whose owner is a dead process of this host. The owner is read
 * again once it is known to be dead: finding that out takes a while, in which an
 * owner that was alive can release the lock and exit, and another take it. */
bool f_lock_stale(const char *path) {
    char host[256], *pid = f_read_line(path, "pid", 64), *owner = f_read_line(path, "host", 256), *still = NULL;
    bool dead = pid && owner && this_host(host) && !strcmp(owner, host) && f_process_ended(pid) &&
        (still = f_read_line(path, "pid", 64)) && !strcmp(still, pid);
    free(pid); free(owner); free(still);
    return dead;
}
/* Whether another live process has announced that it breaks this lock. */
static bool breaker_active(const char *path, const char *own) {
    char directory[F_PATH], prefix[300], *name; DIR *dir; struct dirent *entry; bool active = false; size_t length;
    if (f_copy(directory, sizeof(directory), path) || !(name = strrchr(directory, '/'))) return true;
    *name++ = '\0';
    if (f_format(prefix, sizeof(prefix), "%s.breaking.", name) || !(dir = opendir(directory))) return true;
    length = strlen(prefix);
    while (!active && (entry = readdir(dir))) {
        const char *pid = entry->d_name + length;
        active = !strncmp(entry->d_name, prefix, length) && strcmp(entry->d_name, own) && number(pid) && !f_process_ended(pid);
    }
    closedir(dir);
    return active;
}
/* Frees the name in one step, then deletes what was there. A directory left
 * over under the new name received the lock as an entry of itself. */
static bool bury(const char *path) {
    char grave[F_PATH], inside[F_PATH]; const char *name = strrchr(path, '/') + 1;
    if (f_format(grave, sizeof(grave), "%s.dead.%ld", path, (long)getpid()) || f_path(inside, sizeof(inside), grave, name)) return false;
    empty(inside); empty(grave);
    if (rename(path, grave)) return false;
    empty(grave);
    return true;
}
/* Announce, look for others who did, look at the owner again, and only then
 * remove. Of two processes that both saw the dead owner, the slower would
 * otherwise delete the lock that the faster had taken in between: each
 * announces before it looks, so at least one sees the other, and a lock taken
 * since the first look has a live owner. */
bool f_lock_break(const char *path) {
    char claim[F_PATH]; int fd; bool broken;
    if (!f_lock_stale(path) || f_format(claim, sizeof(claim), "%s.breaking.%ld", path, (long)getpid())) return false;
    if ((fd = open(claim, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0) return false;
    close(fd);
    broken = !breaker_active(path, strrchr(claim, '/') + 1) && f_lock_stale(path) && bury(path);
    (void)unlink(claim);
    return broken;
}

static long tries(long usual) {
    const char *text = getenv("HYDRA_LOCK_RETRIES");
    return text && number(text) && strlen(text) < 9 ? strtol(text, NULL, 10) : usual;
}
bool f_lock_at(const char *path, const char *operation, long attempts) {
    const struct timespec pause = {0, RETRY_MS * 1000000L};
    for (long left = attempts; left > 0 && !f_stopped; left--) {
        if (take(path, operation) || (f_lock_break(path) && take(path, operation))) return true;
        if (left > 1) nanosleep(&pause, NULL);
    }
    return false;
}
void f_unlock_at(const char *path) {
    char own[32], *pid;
    if (f_format(own, sizeof(own), "%ld", (long)getpid())) return;
    pid = f_read_line(path, "pid", 64);
    if (pid && !strcmp(pid, own)) empty(path);
    free(pid);
}
bool f_lock(const char *name, const char *operation) { return f_lock_within(name, operation, 100); }
bool f_lock_within(const char *name, const char *operation, long attempts) { return f_lock_tries(name, operation, tries(attempts)); }
bool f_lock_tries(const char *name, const char *operation, long attempts) {
    char path[F_PATH], directory[F_PATH];
    return lock_path(path, name) && !f_path(directory, sizeof(directory), f_home, "locks") && !f_mkdirs(directory) && f_lock_at(path, operation, attempts);
}
void f_unlock(const char *name) {
    char path[F_PATH];
    if (lock_path(path, name)) f_unlock_at(path);
}
