#ifndef HYDRA_FLEET_TASK_H
#define HYDRA_FLEET_TASK_H
#include "fleet/fleet.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"

/* A package fits in one bounded fleet request, including its JSON envelope. */
#define TASK_PACKAGE_LIMIT (F_LIMIT / 2)
#define TASK_FILE_LIMIT (512U * 1024U)
#define TASK_FILES 64
bool task_path(const char *path);
bool task_hex(const char *text, size_t length);
bool task_keys(json_object *object, const char *const keys[]);
/* Validation also creates a canonical copy; the caller owns the result. */
json_object *task_spec(json_object *input, bool prepared);
int task_json_hash(json_object *object, char digest[65]);
/* The checked specification in the package file at path, read without the
 * source bundle beside it. digest is what the acceptance record says it is;
 * the specification is hashed against it. NULL when the file is not laid out
 * as task_prepare writes it, which says nothing about whether it is damaged:
 * the caller then reads it whole. Damage inside the bundle goes unnoticed here,
 * so launch and result verification, which use it, do not call this. */
json_object *task_package_spec(const char *path, const char *digest);
/* Borrowed roots; NULL input_source selects the resolved source directory.
 * Caller owns the returned envelope. */
json_object *task_prepare(const char *source, const char *input_source, json_object *spec);
json_object *task_inspect(json_object *package);
json_object *task_cli(int argc, char **argv);
json_object *task_remote_cli(int argc, char **argv);
json_object *task_announce_cli(int argc, char **argv);
bool task_observation_response_valid(json_object *data, const char *id);
json_object *task_serve(json_object *request);
/* generation is the submitter's assignment generation (1 when unstated). */
json_object *task_accept(json_object *package, const char *key, int generation);
/* Durable withdrawal of accepted, never-launched work; running work is refused. */
json_object *task_withdraw(const char *id);
/* NULL when a start/resume may proceed; otherwise a withdrawn or stale_generation error. */
json_object *task_generation_fence(const char *id, json_object *request);
/* One client-side submission to a registered alias; package is borrowed. */
json_object *task_remote_submit(const char *host, json_object *package, const char *key, const char *trust, int generation, unsigned seconds);
json_object *task_status(const char *id);
/* Receiver-owned read-only execution observations. Returned JSON belongs to caller. */
json_object *task_observation(const char *id, json_object *request);
json_object *task_overview(void);
/* Opens, creating as needed, $HYDRA_HOME/fleet/NAME, and CHILD in it unless
 * NULL, and stores its path. No link is followed below the home, and every
 * directory must be the user's own and not writable by others; strict also
 * refuses a last directory that others can read or enter. */
int task_fleet_directory(const char *name, const char *child, bool strict, char path[F_PATH]);
int task_store_root(char root[F_PATH]);
int task_sync_dir(const char *path);
/* One durable record in a task directory (f_write_at): NAME is replaced or
 * created whole, or the call fails and NAME keeps what it held. The
 * directory itself may not be a symbolic link. */
int task_write_file(const char *directory, const char *name, const char *data, size_t size, bool replace);
int task_write_json(const char *directory, const char *name, json_object *value, bool replace);
json_object *task_read_record(const char *directory, const char *name);
json_object *task_start(const char *id, const char *trust);
json_object *task_resume(const char *id, const char *trust);
json_object *task_approval(const char *id, json_object *request);
int task_workspace(const char *directory, json_object *state);
bool task_no_agent_workers(json_object *state);
bool task_owner_active(const char *directory);
/* state.json. *abandoned: it records work in progress and no owner is left to
 * finish it. An owner that ends between the two reads is not abandonment. */
json_object *task_read_state(const char *directory, bool *abandoned);
bool task_runtime_valid(json_object *state);
void task_execute(const char *directory, json_object *package, json_object *state, bool resume);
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
/* Arguments are borrowed. These functions persist shell admission evidence. */
int task_admission_request(const char *directory, json_object *state, json_object *accepted, json_object *spec);
int task_admission_context(const char *directory, json_object *state, json_object *spec);
int task_admission_wait(const char *directory, json_object *state, struct task_control *control);
/* The pause after one of previous ms (0 for the first), in ms. */
long task_admission_pause_ms(long previous);
void task_admission_close(const char *directory, json_object *state, bool confirmed);
/* confirmed must reflect independent managed child termination evidence. */
void task_admission_children(json_object *state, bool confirmed);
int task_control_open(struct task_control *control, const char *directory, const char *digest, json_object *state, json_object *limits);
void task_control_close(struct task_control *control);
void task_cancel_view(const char *directory, const char *digest, json_object *state);
json_object *task_cancel(const char *id);
json_object *task_logs(const char *id, json_object *request);
int task_git(const char *directory, char *const args[], struct f_capture *cap);
/* task_git, keeping only the exit status. */
int task_git_ok(const char *directory, char *const args[]);
int task_file_copy(const char *root, const char *relative, const char *destination);
json_object *task_result(const char *id);
json_object *task_result_heads(const char *directory, json_object *state, const char *scratch);
int task_result_files(json_object *files, const char *root, const char *relative, const char *scratch, size_t *remaining);
int task_result_evidence(json_object *files, const char *directory, json_object *state, json_object *heads, const char *scratch);
json_object *task_result_verify(json_object *envelope);
int task_result_seal(const char *directory, json_object *state);
int task_finish(const char *directory, json_object *state);
int task_result_bindings(json_object *result, const char *scratch);
int task_owned_directory(int parent, const char *name, bool create);
int task_collection_root(const char *project, char root[F_PATH], bool create);
json_object *task_collect(const char *project, json_object *envelope);
json_object *task_collected(const char *project, const char *id);
json_object *task_collection_cli(int argc, char **argv);
int task_collection_refs(const char *project, const char *id, json_object *result, const char *bundle, bool install);
int task_collection_file(const char *root, const char *relative, const char *hex);
#endif
