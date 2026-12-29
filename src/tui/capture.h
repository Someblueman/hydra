#ifndef HYDRA_TUI_CAPTURE_H
#define HYDRA_TUI_CAPTURE_H
#include "internal.h"

/* Children whose output is read beside the loop (capture.c, child.c). */

struct native_capture {
    pid_t pid;
    int fd, status;
    FILE *output;
    struct timespec started, stop_started;
    long budget_ms;
    size_t bytes;
    bool eof, reaped, failed, timed_out, stopping;
};
/* Bounded captures of read-only children (capture.c). destroy stops one that
 * is still running and waits for it, for a bounded time; stop only asks, so
 * that several can be stopped together and then destroyed (captures_destroy). */
void native_capture_destroy(struct native_capture *p);
void native_capture_stop(struct native_capture *p);
void native_captures_destroy(struct native_capture *const captures[], size_t count);
/* Starts argv in a session of its own, its output on the non-blocking *fd and
 * a temporary file in *output to keep it. On failure nothing is left open:
 * *pid is 0, *fd -1 and *output NULL. */
bool capture_spawn(char *const argv[], pid_t *pid, int *fd, FILE **output);
/* Moves what fd has now to output, up to limit bytes in all; more sets *failed. */
enum capture_input { CAPTURE_OPEN, CAPTURE_ENDED, CAPTURE_BROKEN };
enum capture_input capture_drain(int fd, FILE *output, size_t *bytes, size_t limit, bool *failed);
bool native_capture_start(struct native_capture *p, char *const argv[], long budget_ms);
bool native_capture_step(struct native_capture *p);
FILE *native_capture_result(struct native_capture *p, bool *success);
FILE *native_capture_take(struct native_capture *p);
bool native_detached_start(pid_t *pid, char *const argv[], int input_fd);
/* Default signal dispositions and an empty mask for every child started here
 * (child.c): in a forked child before exec, or as posix_spawn attributes. */
void child_signals(void);
void child_spawn_attributes(posix_spawnattr_t *attributes, short flags);
#endif
