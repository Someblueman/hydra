#ifndef HYDRA_FLEET_SUPPORT_PROCESS_H
#define HYDRA_FLEET_SUPPORT_PROCESS_H
#include "fleet/fleet.h"

/* in_bytes is the child stdin file offset observed after wait, not the bytes
 * staged by the parent; input_complete is true only when the child consumed
 * the complete request. measurement_complete also requires complete output
 * capture; these are transport process stdio counts, never SSH wire bytes.
 * log (else NULL) is what OpenSSH itself logged for a captured session, which
 * err repeats before the child's own stderr. shared_peer is the host key that
 * the shared connection offered to the session checked, else "". */
struct f_capture { char *out, *err, *log; size_t in_bytes, out_bytes, err_bytes; int status; bool input_complete, measurement_complete, timeout, cancelled, stop_unknown; char shared_peer[256]; };
/* Borrowed log descriptors and stop context; remaining budgets span invocations. */
struct f_control {
    bool (*stop)(void *context);
    void (*observe)(void *context, const char *stdout_text, size_t size);
    /* Optional, for a child whose output may be longer than a capture holds.
     * Called after each read of a stream (0 stdout, 1 stderr) that has used
     * bytes captured: answers how many of them, starting at *from, are no
     * longer needed. They leave the capture, so the context counts them. */
    size_t (*release)(void *context, int stream, size_t used, size_t *from);
    void *context;
    unsigned grace_seconds;
    int log_fd[2];
    size_t remaining[2];
    bool truncated, log_error, stop_unknown;
    /* The child leaves a daemon behind that keeps its standard error open
     * (an OpenSSH master): its own exit ends the output, without a grace. */
    bool detaches;
};
extern volatile sig_atomic_t f_stopped;
/* argv/input/control are borrowed. Run initializes caller-owned cap; release its
 * buffers with f_capture_free, including after failure. Free the f_quote result. */
/* The monotonic clock. */
long f_milliseconds(void);
/* Sleeps, or returns early on a signal. */
void f_pause(long milliseconds);
void f_capture_free(struct f_capture *cap);
int f_run(char *const argv[], const char *input, size_t size, unsigned seconds, struct f_capture *cap);
int f_run_controlled(char *const argv[], const char *input, size_t size, unsigned seconds, struct f_capture *cap, struct f_control *control);
/* The pause schedule of run while it waits for a child that closed its streams. */
long f_reap_pause_us(long previous);
/* Starts argv in directory (NULL: here) in a session of its own, with stdin from
 * input, nothing to print to, hangups ignored and the caller's locale back. A terminal that closes
 * afterwards cannot signal it. The PID, or -1. */
pid_t f_detach(const char *directory, int input, char *const argv[]);
char *f_quote(const char *value);
/* Reads the answer to a yes or no question; only y and yes are a yes. Ctrl-C
 * ends the wait and is a no, also for a command that handles it itself. */
bool f_answered_yes(void);
/* Removes Git configuration injected through the environment from this process. */
void f_git_isolate_config(void);
#endif
