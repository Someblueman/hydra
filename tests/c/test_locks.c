#define _XOPEN_SOURCE 700
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
const char *f_home, *f_hydra;

/* What a held lock says about its holder. */
static void names_its_holder(const char *lock) {
    char own[32], host[256], *pid, *owner;
    assert(!gethostname(host, sizeof(host)) && !f_format(own, sizeof(own), "%ld", (long)getpid()));
    pid = f_read_line(lock, "pid", 64); owner = f_read_line(lock, "host", 256);
    assert(pid && !strcmp(pid, own) && owner && !strcmp(owner, host));
    free(pid); free(owner);
}
static int in_child(bool (*check)(const char *lock), const char *lock) {
    pid_t child = fork(); int status;
    assert(child >= 0);
    if (!child) _exit(check(lock) ? 0 : 1);
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    return WEXITSTATUS(status);
}
static bool can_take(const char *lock) { return f_lock_at(lock, "second", 2); }
static bool lets_go(const char *lock) { f_unlock_at(lock); return true; }
/* A holder that is killed releases nothing. */
static void killed_holder(const char *lock) {
    int ready[2]; char mark; pid_t child;
    assert(!pipe(ready) && (child = fork()) >= 0);
    if (!child) {
        if (!f_lock_at(lock, "killed", 1) || write(ready[1], "x", 1) != 1) _exit(1);
        pause();
        _exit(1);
    }
    assert(read(ready[0], &mark, 1) == 1 && !f_lock_at(lock, "too early", 2));
    assert(!kill(child, SIGKILL) && waitpid(child, NULL, 0) == child);
    close(ready[0]); close(ready[1]);
    assert(f_lock_at(lock, "after it", 2));
    names_its_holder(lock);
}
static void put(const char *lock, const char *name, const char *value) {
    char path[F_PATH];
    assert(!f_path(path, sizeof(path), lock, name) && !f_write(path, value, strlen(value), true));
}
/* The lock of an owner chosen by the test, "" for a record that is missing. */
static void plant(const char *lock, const char *pid, const char *host) {
    assert((f_present(lock) == F_MISSING || !f_remove_tree(lock)) && !f_mkdirs(lock));
    put(lock, ".claim", "");
    if (*pid) put(lock, "pid", pid);
    if (*host) put(lock, "host", host);
}
static void ended(char pid[32]) {
    pid_t child = fork();
    assert(child >= 0);
    if (!child) _exit(0);
    assert(waitpid(child, NULL, 0) == child && !f_format(pid, 32, "%ld", (long)child));
}
/* Without evidence that the owner is gone a lock is kept. */
static void doubtful_owner(const char *lock) {
    char host[256], dead[32], own[32], breaker[F_PATH];
    ended(dead);
    assert(!gethostname(host, sizeof(host)) && !f_format(own, sizeof(own), "%ld", (long)getppid()));
    plant(lock, own, host); assert(!f_lock_at(lock, "live owner", 2));
    plant(lock, dead, "different-host"); assert(!f_lock_at(lock, "other host", 2));
    plant(lock, "", host); assert(!f_lock_at(lock, "no owner", 2));
    plant(lock, dead, ""); assert(!f_lock_at(lock, "no host", 2));
    /* Another live process is about to remove the lock. */
    plant(lock, dead, host);
    assert(!f_format(breaker, sizeof(breaker), "%s.breaking.%s", lock, own) && !f_write(breaker, "", 0, true));
    assert(!f_lock_at(lock, "being broken", 2) && !unlink(breaker));
    /* One that died no longer counts. */
    assert(!f_format(breaker, sizeof(breaker), "%s.breaking.%s", lock, dead) && !f_write(breaker, "", 0, true));
    assert(f_lock_at(lock, "a dead breaker", 2) && !unlink(breaker));
    f_unlock_at(lock);
}
/* A process that ended but was never reaped is gone. */
static void unreaped(void) {
    pid_t child = fork(); char pid[32]; siginfo_t info;
    assert(child >= 0);
    if (!child) _exit(0);
    assert(!waitid(P_PID, (id_t)child, &info, WEXITED | WNOWAIT) && !f_format(pid, sizeof(pid), "%ld", (long)child));
    assert(f_process_ended(pid) && waitpid(child, NULL, 0) == child && f_process_ended(pid));
    assert(!f_format(pid, sizeof(pid), "%ld", (long)getpid()) && !f_process_ended(pid) && !f_process_ended("") && !f_process_ended("1x"));
}
/* The owner releases the lock and exits while it is looked at, and a live
 * process takes it: this ps does both and then says that the first one ended. */
static void taken_meanwhile(const char *lock, const char *directory) {
    char host[256], pid[32], script[F_PATH], text[F_PATH + 128], path[F_PATH]; pid_t child = fork(); siginfo_t info;
    const char *before = getenv("PATH"); char *usual;
    assert(child >= 0);
    if (!child) _exit(0);
    assert(before && (usual = strdup(before)) && !waitid(P_PID, (id_t)child, &info, WEXITED | WNOWAIT));
    assert(!gethostname(host, sizeof(host)) && !f_format(pid, sizeof(pid), "%ld", (long)child));
    plant(lock, pid, host);
    assert(!f_format(script, sizeof(script), "%s/ps", directory) && !f_format(path, sizeof(path), "%s:%s", directory, usual));
    assert(!f_format(text, sizeof(text), "#!/bin/sh\necho %ld > '%s/pid'\necho Z\n", (long)getpid(), lock));
    assert(!f_write(script, text, strlen(text), true) && !chmod(script, 0700) && !setenv("PATH", path, 1));
    assert(!f_lock_stale(lock));
    assert(!setenv("PATH", usual, 1) && !unlink(script) && waitpid(child, NULL, 0) == child);
    free(usual);
    f_unlock_at(lock);
    assert(f_present(lock) == F_MISSING);
}
/* Takes the lock and is alone while it has it. */
static bool alone(const char *lock) {
    char inside[F_PATH];
    if (f_format(inside, sizeof(inside), "%s.inside", lock) || !f_lock_at(lock, "contention", 600)) return false;
    if (mkdir(inside, 0700)) return false;
    nanosleep(&(struct timespec){0, 10000000L}, NULL);
    if (rmdir(inside)) return false;
    f_unlock_at(lock);
    return true;
}
/* Several find the same dead owner at once. One that removed the lock that
 * another had just taken over would let two in. */
static void contended(const char *lock) {
    enum { WAITERS = 8 };
    char host[256], dead[32]; pid_t waiters[WAITERS]; int status;
    ended(dead); assert(!gethostname(host, sizeof(host)));
    plant(lock, dead, host);
    for (int i = 0; i < WAITERS; i++) {
        assert((waiters[i] = fork()) >= 0);
        if (!waiters[i]) _exit(alone(lock) ? 0 : 1);
    }
    for (int i = 0; i < WAITERS; i++) assert(waitpid(waiters[i], &status, 0) == waiters[i] && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(f_present(lock) == F_MISSING);
}
int main(void) {
    char directory[] = "/tmp/hydra-test-locks.XXXXXX", lock[64];
    assert(mkdtemp(directory) && !f_format(lock, sizeof(lock), "%s/lock", directory));
    assert(f_lock_at(lock, "first", 1));
    names_its_holder(lock);
    assert(in_child(can_take, lock) == 1);
    /* Only its holder can release it. */
    assert(!in_child(lets_go, lock) && f_present(lock) == F_FOUND);
    f_unlock_at(lock);
    assert(f_present(lock) == F_MISSING);
    killed_holder(lock);
    f_unlock_at(lock);
    doubtful_owner(lock);
    unreaped();
    taken_meanwhile(lock, directory);
    contended(lock);
    /* Nothing is left beside the lock either. */
    assert(!rmdir(directory));
    puts("Locks passed");
    return 0;
}
