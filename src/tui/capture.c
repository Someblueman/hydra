#include "internal.h"
#include "capture.h"
#include "terminal.h"
#include "wake.h"
#include <poll.h>
/* Bounded read-only subprocess capture. The caller owns the stream and process;
 * step never waits for a child, so terminal I/O can continue during observations. */
#define CAPTURE_STOP_GRACE_MS 750L
/* After the session was killed: how long its output may stay open, and then
 * how long the killed leader may take to end, before the capture stops
 * waiting for each. Stopping a capture therefore takes at most their sum. */
#define CAPTURE_EOF_GRACE_MS 250L
#define CAPTURE_REAP_GRACE_MS 1000L
#define CAPTURE_EOF_GIVEN_UP_MS (CAPTURE_STOP_GRACE_MS + CAPTURE_EOF_GRACE_MS)
#define CAPTURE_REAP_GIVEN_UP_MS (CAPTURE_EOF_GIVEN_UP_MS + CAPTURE_REAP_GRACE_MS)
static void capture_wake(const struct native_capture *p);

/* SIGTERM first, then SIGKILL for the whole session once the grace has passed.
 * Nothing in the session survives that, so output still open
 * CAPTURE_EOF_GRACE_MS later is held by a descendant that left the session (a
 * daemon the producer started): not this capture's to signal, and not to be
 * waited for. Closing the read end then ends the wait for EOF; the capture
 * has already failed. */
static void stop_capture(struct native_capture *p) {
    long waited;
    if (!p->stopping) {
        p->stopping=true; p->failed=true;
        (void)clock_gettime(CLOCK_MONOTONIC,&p->stop_started);
        /* The producer owns any nested process groups and temporary files. */
        (void)kill(-p->pid,SIGTERM); (void)kill(p->pid,SIGTERM);
    }
    waited=elapsed_ms(&p->stop_started);
    if (waited<CAPTURE_STOP_GRACE_MS) return;
    /* The leader is unreaped: see reap_capture. */
    kt_session_kill(p->pid);
    (void)kill(-p->pid,SIGKILL); (void)kill(p->pid,SIGKILL);
    if (!p->eof && waited>=CAPTURE_EOF_GIVEN_UP_MS) { close(p->fd); p->fd=-1; p->eof=true; }
}

/* The leader stays unreaped for as long as its group may be signalled, so that
 * the group's ID cannot be reused meanwhile: until its output closed, or until
 * the session was killed and the wait for its output given up. Either way
 * nothing here signals the group once the leader is reaped. A leader that
 * SIGKILL has not ended within CAPTURE_REAP_GRACE_MS is left to the system
 * and never signalled again. */
static void reap_capture(struct native_capture *p) {
    pid_t result=waitpid(p->pid,&p->status,WNOHANG);
    if (result==p->pid) p->reaped=true;
    else if (result<0 && errno!=EINTR) { p->failed=true; p->reaped=true; }
    else if (p->stopping && elapsed_ms(&p->stop_started)>=CAPTURE_REAP_GIVEN_UP_MS) { p->status=0; p->reaped=true; }
}

/* Asks a running capture to stop without waiting for it. */
void native_capture_stop(struct native_capture *p) {
    if (p->pid>0 && !p->reaped) stop_capture(p);
}

/* Stops a running capture and waits for it to end. The wait is bounded by
 * the graces above whatever the producer or its descendants do, so quitting
 * cannot hang on a child that keeps its output open. */
void native_capture_destroy(struct native_capture *p) {
    if (p->pid>0 && !p->reaped) {
        const struct timespec pause={0,10000000L};
        stop_capture(p);
        while (!native_capture_step(p)) (void)nanosleep(&pause,NULL);
    }
    if (p->fd>=0) close(p->fd);
    if (p->output) fclose(p->output);
    memset(p,0,sizeof(*p)); p->fd=-1;
}

/* Several at once: all are asked to stop before any is waited for, so their
 * graces run together and the whole takes one, not one each. */
void native_captures_destroy(struct native_capture *const captures[], size_t count) {
    size_t i;
    for (i=0;i<count;i++) native_capture_stop(captures[i]);
    for (i=0;i<count;i++) native_capture_destroy(captures[i]);
}

bool capture_spawn(char *const argv[], pid_t *pid, int *fd, FILE **output) {
    int pipes[2];
    *pid=0; *fd=-1;
    if (!(*output=tmpfile())) return false;
    if (fcntl(fileno(*output),F_SETFD,FD_CLOEXEC)<0 || pipe(pipes)<0) goto fail;
    if (fcntl(pipes[0],F_SETFD,FD_CLOEXEC)<0 || fcntl(pipes[1],F_SETFD,FD_CLOEXEC)<0 ||
        fcntl(pipes[0],F_SETFL,O_NONBLOCK)<0) goto fail_pipes;
    *pid=fork();
    if (*pid==0) {
        int null_fd;
        if (setsid()<0 || (null_fd=open("/dev/null",O_RDWR))<0) _exit(126);
        if (dup2(pipes[1],STDOUT_FILENO)<0 || dup2(null_fd,STDIN_FILENO)<0 ||
            dup2(null_fd,STDERR_FILENO)<0) _exit(126);
        close(null_fd); close(pipes[0]); close(pipes[1]);
        child_signals();
        execvp(argv[0],argv); _exit(127);
    }
    if (*pid<0) { *pid=0; goto fail_pipes; }
    close(pipes[1]); *fd=pipes[0];
    return true;
fail_pipes:
    close(pipes[0]); close(pipes[1]);
fail:
    fclose(*output); *output=NULL; return false;
}

enum capture_input capture_drain(int fd, FILE *output, size_t *bytes, size_t limit, bool *failed) {
    for (size_t chunks=0; chunks<32; chunks++) {
        char chunk[8192];
        ssize_t n=read(fd,chunk,sizeof(chunk));
        if (!n) return CAPTURE_ENDED;
        if (n<0) return errno==EAGAIN || errno==EINTR ? CAPTURE_OPEN : CAPTURE_BROKEN;
        /* Drain discarded output while a cancelled producer unwinds. */
        if (*failed) continue;
        if ((size_t)n>limit-*bytes || fwrite(chunk,1,(size_t)n,output)!=(size_t)n) *failed=true;
        else *bytes+=(size_t)n;
    }
    return CAPTURE_OPEN;
}

bool native_capture_start(struct native_capture *p, char *const argv[], long budget_ms) {
    memset(p,0,sizeof(*p)); p->budget_ms=budget_ms;
    if (!capture_spawn(argv,&p->pid,&p->fd,&p->output)) return false;
    (void)clock_gettime(CLOCK_MONOTONIC,&p->started);
    capture_wake(p);
    return true;
}

static void drain_capture(struct native_capture *p) {
    enum capture_input input=capture_drain(p->fd,p->output,&p->bytes,MAX_DATA_BYTES,&p->failed);
    if (input==CAPTURE_ENDED) p->eof=true;
    if (input==CAPTURE_BROKEN) p->failed=true;
}

/* What would make stepping this capture again worthwhile: more output or its
 * end, its deadline, or the end of the grace given to a stopped producer.
 * The producer's exit arrives as a signal. */
static void capture_wake(const struct native_capture *p) {
    if (!p->eof) wake_fd(p->fd, POLLIN);
    if (!p->stopping) { wake_at(&p->started, p->budget_ms); return; }
    if (elapsed_ms(&p->stop_started) < CAPTURE_STOP_GRACE_MS) wake_at(&p->stop_started, CAPTURE_STOP_GRACE_MS);
    else wake_after(40);
}

bool native_capture_step(struct native_capture *p) {
    if (!p->pid) return true;
    if (elapsed_ms(&p->started)>=p->budget_ms || terminal_stopped()) { p->timed_out=true; p->failed=true; }
    if (!p->eof) drain_capture(p);
    if (p->failed && !p->reaped) stop_capture(p);
    /* Retain the leader until EOF so its process-group ID cannot be reused. */
    if (!p->reaped && p->eof) reap_capture(p);
    if (!p->reaped || !p->eof) capture_wake(p);
    return p->reaped && p->eof;
}

/* Transfer complete stdout even on a normal nonzero exit, for compiler
 * diagnostics. Timeout/transport failures never become complete documents. */
FILE *native_capture_result(struct native_capture *p, bool *success) {
    FILE *out=NULL;
    *success=p->reaped && WIFEXITED(p->status) && WEXITSTATUS(p->status)==0 && !p->failed;
    if (p->reaped && p->eof && WIFEXITED(p->status) && !p->failed && fflush(p->output)==0 && fseek(p->output,0,SEEK_SET)==0) {
        out=p->output; p->output=NULL;
    }
    native_capture_destroy(p);
    return out;
}
FILE *native_capture_take(struct native_capture *p) {
    bool success;
    FILE *out=native_capture_result(p,&success);
    if (!success && out) { fclose(out); out=NULL; }
    return out;
}

/* Mutation owners are deliberately separate from captures: no pipe, terminal,
 * timeout or UI cleanup can terminate them. Callers reap without signalling. */
bool native_detached_start(pid_t *pid, char *const argv[], int input_fd) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    int result;
    posix_spawn_file_actions_init(&actions);
    child_spawn_attributes(&attributes,POSIX_SPAWN_SETPGROUP); posix_spawnattr_setpgroup(&attributes,0);
    if (input_fd>=0) {
        posix_spawn_file_actions_adddup2(&actions,input_fd,STDIN_FILENO);
        posix_spawn_file_actions_addclose(&actions,input_fd);
    } else posix_spawn_file_actions_addopen(&actions,STDIN_FILENO,"/dev/null",O_RDONLY,0);
    posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,"/dev/null",O_WRONLY,0);
    posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);
    result=posix_spawnp(pid,argv[0],&actions,&attributes,argv,environ);
    posix_spawn_file_actions_destroy(&actions); posix_spawnattr_destroy(&attributes);
    if (result) *pid=0;
    return result==0;
}
