#ifndef HYDRA_FLEET_TASK_CONTROL_H
#define HYDRA_FLEET_TASK_CONTROL_H
#include "fleet/support/process_control.h"
#include "fleet/task/task.h"

/* For the owner of a running task: what it measures of it and how it stops it. */

/* Owner-side resource probe around the execution phase (telemetry block 1). */
struct task_telemetry { int64_t monotonic, user_us, system_us, maxrss; bool valid; };
void task_telemetry_begin(struct task_telemetry *probe);
void task_telemetry_record(json_object *state, const struct task_telemetry *before, bool started, bool reaped);
struct task_control {
    struct f_control process;
    const char *directory, *digest;
    json_object *state;
    bool cancel_seen;
};
int task_control_open(struct task_control *control, const char *directory, const char *digest, json_object *state, json_object *limits);
void task_control_close(struct task_control *control);
int task_admission_wait(const char *directory, json_object *state, struct task_control *control);
/* The pause after one of previous ms (0 for the first), in ms. */
long task_admission_pause_ms(long previous);
#endif
