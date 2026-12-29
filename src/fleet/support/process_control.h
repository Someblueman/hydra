#ifndef HYDRA_FLEET_SUPPORT_PROCESS_CONTROL_H
#define HYDRA_FLEET_SUPPORT_PROCESS_CONTROL_H
#include "fleet/support/process.h"

/* For the few callers that watch or stop a child while it runs. Most start
 * one with f_run (process.h) and are not rebuilt when this changes. */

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
/* f_run with a control, which is borrowed. */
int f_run_controlled(char *const argv[], const char *input, size_t size, unsigned seconds, struct f_capture *cap, struct f_control *control);
/* How long run waits for more output of a child that has been quiet for quiet
 * milliseconds and has left of them until its deadline. */
long f_quiet_tick_ms(long quiet, long left);
#endif
