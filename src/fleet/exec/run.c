#define _XOPEN_SOURCE 700
#include "fleet/exec/exec.h"
#include "fleet/support/files.h"
#include "fleet/workflow/workflow_drive.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* --- signals --- */

static volatile sig_atomic_t asked;
static void on_stop(int signal_number) { asked = signal_number; }
static void on_child(int signal_number) { (void)signal_number; }
static const int stops[] = {SIGINT, SIGTERM, SIGHUP};
#define STOPS (sizeof(stops) / sizeof(*stops))
/* The signals are held back except while this process waits, so none is lost
 * between a look and the wait. */
struct signals { struct sigaction stop[STOPS], child; sigset_t mask; };
static void signals_hold(struct signals *before) {
    struct sigaction stop = {.sa_handler = on_stop}, child = {.sa_handler = on_child, .sa_flags = SA_RESTART}; sigset_t held;
    sigemptyset(&stop.sa_mask); sigemptyset(&child.sa_mask); sigemptyset(&held);
    for (size_t i = 0; i < STOPS; i++) {
        (void)sigaddset(&held, stops[i]);
        (void)sigaction(stops[i], NULL, &before->stop[i]);
        if (before->stop[i].sa_handler != SIG_IGN) (void)sigaction(stops[i], &stop, NULL);
    }
    (void)sigaddset(&held, SIGCHLD);
    (void)sigaction(SIGCHLD, &child, &before->child);
    (void)sigprocmask(SIG_BLOCK, &held, &before->mask);
}
static void signals_usual(const struct signals *before) {
    for (size_t i = 0; i < STOPS; i++) (void)sigaction(stops[i], &before->stop[i], NULL);
    (void)sigaction(SIGCHLD, &before->child, NULL);
    (void)sigprocmask(SIG_SETMASK, &before->mask, NULL);
}

/* --- the processes --- */

/* worker-pids names them while they work: the control centre looks there. */
struct crew { const struct exec_run *run; struct signals before; pid_t *pids; size_t next, working; int list; bool stopped; };
/* Ctrl-C is this process's to act on. */
static void become_worker(const struct crew *crew, const struct exec_head *head) {
    signals_usual(&crew->before);
    (void)signal(SIGINT, SIG_IGN); (void)signal(SIGQUIT, SIG_IGN);
    exec_look_after(crew->run, head);
    (void)fflush(stdout); (void)fflush(stderr);
    _exit(0);
}
static void hire(struct crew *crew) {
    char line[32]; pid_t pid = fork();
    if (!pid) become_worker(crew, &crew->run->heads[crew->next]);
    crew->pids[crew->next++] = pid > 0 ? pid : 0;
    if (pid < 0) { perror("Error: cannot start another process"); return; }
    crew->working++;
    if (f_format(line, sizeof(line), "%ld\n", (long)pid) || f_write_all(crew->list, line, strlen(line))) fputs("Error: cannot record the processes of this run\n", stderr);
}
static bool one_ended(struct crew *crew) {
    pid_t pid = waitpid(-1, NULL, WNOHANG);
    for (size_t i = 0; pid > 0 && i < crew->next; i++) if (crew->pids[i] == pid) { crew->pids[i] = 0; crew->working--; }
    return pid > 0;
}
/* What looks after an agent records that it was stopped and ends the agent. A
 * command is ended with the process that looks after it, and so its place on
 * this computer stays taken: nobody saw all of it end. */
static void pass_on(struct crew *crew) {
    asked = 0;
    crew->stopped = true;
    for (size_t i = 0; i < crew->next; i++) {
        if (!crew->pids[i]) continue;
        if (crew->run->agent) (void)kill(crew->pids[i], SIGTERM); else wdr_signal_tree(crew->pids[i], SIGTERM);
    }
}
static void work(struct crew *crew) {
    while (crew->working || (crew->next < crew->run->count && !crew->stopped)) {
        if (asked) pass_on(crew);
        while (!crew->stopped && crew->next < crew->run->count && (int64_t)crew->working < crew->run->jobs) hire(crew);
        if (crew->working && !one_ended(crew) && !asked) (void)sigsuspend(&crew->before.mask);
    }
    if (asked) pass_on(crew);
}
bool exec_run_all(const struct exec_run *run) {
    struct crew crew = {.run = run, .pids = calloc(run->count, sizeof(*crew.pids))}; char path[F_PATH];
    if (!crew.pids || f_path(path, sizeof(path), run->directory, "worker-pids") || (crew.list = open(path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_CLOEXEC, 0600)) < 0) {
        fputs("Error: the record of this run cannot be written\n", stderr);
        free(crew.pids);
        return false;
    }
    (void)fflush(stdout); (void)fflush(stderr);
    signals_hold(&crew.before);
    work(&crew);
    signals_usual(&crew.before);
    (void)close(crew.list); (void)unlink(path);
    free(crew.pids);
    return !crew.stopped;
}
