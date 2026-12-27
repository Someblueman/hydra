#define _XOPEN_SOURCE 700
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
const char *f_home, *f_hydra;

/* What a held lock says about its holder, as lib/locks.sh reads it. */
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
    assert(!rmdir(directory));
    puts("Locks passed");
    return 0;
}
