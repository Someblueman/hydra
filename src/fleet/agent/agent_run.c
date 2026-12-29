#include "fleet/messages/messages.h"
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process_control.h"
#include "fleet/agent/agent.h"
#include "fleet/task/task.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Borrowed strings from the argv of hydra-fleet agent-run. */
struct run_request {
    const char *profile, *prompt_path, *directory, *project, *head, *instance;
    const char *resume_run, *answer_path, *seconds_text, *required, *retain_text;
    bool preflight, unattended;
};
static int run_request_parse(int argc, char **argv, struct run_request *request) {
    memset(request, 0, sizeof(*request));
    request->preflight = argc == 4 && !strcmp(argv[0], "preflight");
    if (!request->preflight && (argc != 13 || strcmp(argv[0], "run") || (strcmp(argv[12], "0") && strcmp(argv[12], "1")))) return -1;
    request->profile = argv[1];
    request->prompt_path = argv[2];
    if (request->preflight) { request->required = argv[3]; return 0; }
    request->directory = argv[3];
    request->project = argv[4];
    request->head = argv[5];
    request->instance = argv[6];
    request->resume_run = argv[7];
    request->answer_path = argv[8];
    request->seconds_text = argv[9];
    request->required = argv[10];
    request->retain_text = argv[11];
    request->unattended = !strcmp(argv[12], "1");
    return 0;
}

static char *prompt_read(const char *path) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK); struct stat st; char *text = NULL;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > AGENT_PROMPT_LIMIT) goto done;
    text = malloc(AGENT_PROMPT_LIMIT + 1);
    if (text) {
        size_t count;
        if (f_read_fd(fd, text, AGENT_PROMPT_LIMIT, &count) || count != (size_t)st.st_size || memchr(text, '\0', count)) { free(text); text = NULL; }
        else {
            json_object *string = json_object_new_string(text), *checked = f_parse_value(json_object_to_json_string_ext(string, JSON_C_TO_STRING_PLAIN));
            if (!checked) { free(text); text = NULL; }
            json_object_put(string); json_object_put(checked);
        }
    }
done:
    close(fd); return text;
}
static bool requires(json_object *profile, const char *list) {
    char *copy = strdup(list), *cursor = copy; bool supported = copy != NULL;
    while (supported && cursor && *cursor) {
        char *name = cursor; cursor = strchr(cursor, ','); if (cursor) *cursor++ = '\0';
        supported = agent_capability(profile, name) && (!cursor || *cursor);
    }
    free(copy); return supported;
}
static bool identity(const char *value, const char *prefix) { return f_name(value) && !strncmp(value, prefix, strlen(prefix)) && strlen(value) < 128; }
static int session_new(char output[129]) {
    FILE *random = fopen("/dev/urandom", "rb"); unsigned char bytes[16];
    if (!random) return -1;
    size_t count = fread(bytes, 1, sizeof(bytes), random); fclose(random); if (count != sizeof(bytes)) return -1;
    bytes[6] = (bytes[6] & 15) | 64; bytes[8] = (bytes[8] & 63) | 128;
    snprintf(output, 129, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
    return 0;
}
static int resume_session(json_object *profile, const struct run_request *request, const char *worktree,
                          const char *hash, struct agent_stream *stream, json_object **prior) {
    char path[F_PATH];
    if (*request->resume_run) {
        if (!identity(request->resume_run, "run_") || !agent_capability(profile, "resume") ||
            snprintf(path, sizeof(path), "%s/projects/%s/exec/%s/%s/agent.json", f_state_root(), request->project, request->resume_run, request->head) >= (int)sizeof(path)) return -1;
        *prior = f_read_json(path, AGENT_OUTPUT_LIMIT);
        if (!f_number_is(*prior, "schema_version", 1) || !f_string(*prior, "instance_id") || strcmp(f_string(*prior, "instance_id"), request->instance) ||
            !f_string(*prior, "project_id") || strcmp(f_string(*prior, "project_id"), request->project) || !f_string(*prior, "head_id") || strcmp(f_string(*prior, "head_id"), request->head) ||
            !f_string(*prior, "worktree") || strcmp(f_string(*prior, "worktree"), worktree) ||
            !f_string(*prior, "profile_sha256") || strcmp(f_string(*prior, "profile_sha256"), hash) || !f_string(*prior, "session_id") ||
            !f_number_is(*prior, "exit_status", 0) || f_copy(stream->session, sizeof(stream->session), f_string(*prior, "session_id"))) return -1;
    } else if (!strcmp(f_string(profile, "session"), "generated") && session_new(stream->session)) return -1;
    return 0;
}
/* Adds the messages queued for this turn boundary to the prompt. */
static int apply_steering(json_object *profile, char **prompt, struct agent_stream *stream, size_t *steering_bytes) {
    static const char separator[] = "\n\nQueued steering at this turn boundary:\n";
    size_t used = strlen(*prompt) + strlen(separator); struct hydra_text messages = {0}, joined = {0}; char *text, *whole;
    if (!agent_capability(profile, "safe-point")) return 0;
    if (message_safe_point(stream->branch, stream->instance, used < AGENT_PROMPT_LIMIT ? AGENT_PROMPT_LIMIT - used : 0, &messages)) { hydra_text_free(&messages); return -1; }
    if (!(text = hydra_text_take(&messages))) return -1;
    if (*text) {
        *steering_bytes = strlen(text);
        hydra_text_add(&joined, *prompt); hydra_text_add(&joined, separator); hydra_text_add(&joined, text);
        if (!(whole = hydra_text_take(&joined))) { free(text); return -1; }
        free(*prompt); *prompt = whole;
    }
    free(text);
    return agent_stop(stream) ? -1 : 0;
}
/* An exit status of 0 says nothing about the work; the provider's last word does. */
static int ended_status(const struct agent_stream *stream, const struct f_capture *cap) {
    return !cap->status && (stream->ended == AGENT_ENDED_BADLY || agent_unfinished(stream)) ? 1 : cap->status;
}
static const char *end_state(int status, const struct f_capture *cap, const struct agent_stream *stream) {
    const char *end_state = status ? "failed" : "completed";
    if (cap->status == 130) end_state = "cancelled";
    if (cap->timeout) end_state = "timed_out";
    if (stream->permission) end_state = "permission_required";
    if (stream->malformed) end_state = "malformed_output";
    if (stream->stale) end_state = "stale_instance";
    return end_state;
}
/* Caller owns the returned observation object; stream and capture are borrowed. */
static json_object *observations(const struct agent_stream *stream, const struct f_capture *cap,
                             bool invoked, bool resumed, int status, size_t steering_bytes,
                             json_object *profile) {
    json_object *observed = json_object_new_object();
    json_object_object_add(observed, "headless", invoked ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "prompt", invoked && strcmp(f_string(profile, "prompt"), "none") ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "observations", json_object_array_length(stream->events) ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "resume", resumed && stream->session_seen && !status ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "cancel", invoked && !cap->stop_unknown && !cap->timeout && (cap->cancelled || f_stopped) && !stream->permission && !stream->stale && !stream->malformed ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "safe-point", invoked && steering_bytes ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "permission-requests", stream->permission ? json_object_new_boolean(true) : NULL);
    json_object_object_add(observed, "usage", f_field(stream->usage, "input_tokens") || f_field(stream->usage, "output_tokens") || f_field(stream->usage, "cost_usd") ? json_object_new_boolean(true) : NULL);
    return observed;
}
/* A private, bounded copy of provider stdout while the provider runs, so a
 * read-only view can follow the step. It is removed when the step ends:
 * keeping provider output stays the explicit --retain choice. */
#define AGENT_LIVE_STREAM ".provider-stdout"
static int live_stream_open(const char *directory) {
    char path[F_PATH];
    int fd;
    if (f_path(path, sizeof(path), directory, AGENT_LIVE_STREAM)) return -1;
    (void)unlink(path);
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_APPEND, 0600);
    if (fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC)) { close(fd); (void)unlink(path); fd = -1; }
    return fd;
}
static void live_stream_close(int fd, const char *directory) {
    char path[F_PATH];
    if (fd >= 0) close(fd);
    if (!f_path(path, sizeof(path), directory, AGENT_LIVE_STREAM)) (void)unlink(path);
}
/* Configuration is recorded at launch; observations only from the stream. */
static void record_model_configuration(json_object *record, json_object *profile, json_object *args) {
    json_object *configuration = agent_configuration(profile, args);
    if (configuration) json_object_object_add(record, "configuration", configuration);
}
static void record_model_observation(json_object *record, const struct agent_stream *stream) {
    if (stream->observed_model[0]) f_string_add(record, "observed_model", stream->observed_model);
    if (stream->observed_effort[0]) f_string_add(record, "observed_reasoning_effort", stream->observed_effort);
}
/* The arguments of an unattended run include the options that let the agent
 * work; added holds those. */
static bool add_permissions(json_object *args, const struct run_request *request, json_object **added) {
    bool failed = false;
    if (!args) return false;
    if (request->unattended) *added = agent_permissions(request->profile, args, &failed);
    return !failed;
}
static void record_permissions(json_object *record, json_object *added) {
    if (added) json_object_object_add(record, "permission_options", json_object_get(added));
}
/* What the receipt, --retain and a plain-output answer need of the output. A
 * provider may print more: the rest is decoded, counted and forgotten. */
static void keep_output(struct agent_stream *stream, bool retain) {
    stream->keep[0] = retain || !strcmp(stream->adapter, "none") ? AGENT_OUTPUT_LIMIT : 0;
    stream->keep[1] = retain ? AGENT_OUTPUT_LIMIT : AGENT_EXCERPT_SOURCE;
}
/* Borrow profile, argv storage, prompt, stream and cap. Cap buffers remain caller-owned. */
static bool invoke_agent(json_object *profile, json_object *args, const char *prompt,
                         unsigned seconds, struct agent_stream *stream, struct f_capture *cap, int live_fd) {
    struct f_control control = {0};
    char *command[AGENT_ARGS + 2];
    size_t i;
    for (i = 0; i < json_object_array_length(args); i++) command[i] = (char *)f_text(json_object_array_get_idx(args, i));
    command[i] = NULL;
    control.log_fd[0] = live_fd; control.log_fd[1] = -1; control.remaining[0] = AGENT_OUTPUT_LIMIT;
    control.context = stream; control.stop = agent_stop; control.observe = agent_observe; control.release = agent_release; control.grace_seconds = 1;
    bool stdin_prompt = !strcmp(f_string(profile, "prompt"), "stdin");
    return !f_run_controlled(command, stdin_prompt ? prompt : NULL, stdin_prompt ? strlen(prompt) : 0, seconds ? seconds : 86400, cap, &control) && cap->status != 127;
}

static void record_events(json_object *record, const struct agent_stream *stream) {
    json_object_object_add(record, "events", json_object_get(stream->events));
    if (stream->events_truncated) json_object_object_add(record, "events_truncated", json_object_new_boolean(true));
}

static bool limits_valid(const struct run_request *request) {
    const char *seconds = request->seconds_text;
    return *seconds && strspn(seconds, "0123456789") == strlen(seconds) && strtoul(seconds, NULL, 10) <= 86400 &&
        (!strcmp(request->retain_text, "0") || !strcmp(request->retain_text, "1"));
}
/* The head that the agent runs for: its directory, where its current instance
 * is recorded, and its branch, which the caller frees. */
static bool run_head(const struct run_request *request, char root[F_PATH], char current[F_PATH], char **branch) {
    char path[F_PATH];
    if (!identity(request->project, "project_") || !identity(request->head, "head_") || !identity(request->instance, "instance_") ||
        f_format(root, F_PATH, "%s/projects/%s/heads/%s", f_state_root(), request->project, request->head) ||
        f_path(current, F_PATH, root, "current-instance") || f_path(path, sizeof(path), root, "branch") || !(*branch = f_read(path, 512))) return false;
    (*branch)[strcspn(*branch, "\r\n")] = '\0';
    return true;
}
/* The one of hydra exec (src/fleet/exec) may reach the same deadline before this helper does.
 * Its durable marker distinguishes deadline signals from user cancellation. */
static void deadline_marker(const char *directory, struct f_capture *cap) {
    char path[F_PATH]; struct stat timed;
    if (f_path(path, sizeof(path), directory, ".timed-out") || lstat(path, &timed) || !S_ISREG(timed.st_mode)) return;
    cap->timeout = true; cap->status = 124;
}
static int run_status(struct agent_stream *stream, struct f_capture *cap, bool invoked) {
    if (strcmp(stream->adapter, "none") && stream->received != stream->consumed && !cap->cancelled && !f_stopped && !cap->timeout) stream->malformed = true;
    /* The provider's final status may have arrived while the store was busy. */
    if (invoked && !cap->cancelled && !cap->timeout) agent_observe_final(stream);
    if (stream->stale || stream->malformed) return 125;
    return stream->permission ? 3 : ended_status(stream, cap);
}
static bool write_answer(const char *path, const struct agent_stream *stream, const struct f_capture *cap) {
    bool plain = !strcmp(stream->adapter, "none"); const char *answer = plain ? cap->out : stream->answer;
    size_t bytes = plain ? cap->out_bytes + stream->dropped[0] : answer ? strlen(answer) : 0;
    return answer && bytes <= AGENT_OUTPUT_LIMIT && !f_write(path, answer, bytes, false);
}
/* Keeps the raw output below the head, under the name of the run: the
 * directory above the one of the agent. False when there is no such place. */
static bool retain_output(json_object *record, const char *directory, const char *root, const struct agent_stream *stream, const struct f_capture *cap, int *status) {
    char parent[F_PATH], *slash; bool retained;
    if (f_copy(parent, sizeof(parent), directory) || !(slash = strrchr(parent, '/'))) return false;
    *slash = '\0'; slash = strrchr(parent, '/');
    retained = slash && !agent_retain(root, slash + 1, cap);
    if (!retained) *status = 125;
    json_object_object_add(record, "raw_retained", json_object_new_boolean(retained));
    json_object_object_add(record, "raw_truncated", json_object_new_boolean(cap->out_bytes + stream->dropped[0] > AGENT_OUTPUT_LIMIT || cap->err_bytes + stream->dropped[1] > AGENT_OUTPUT_LIMIT));
    return true;
}
json_object *agent_run_cli(int argc, char **argv) {
    json_object *profile = NULL, *probe = NULL, *result = NULL, *record = NULL, *values = NULL, *args = NULL, *prior = NULL, *added = NULL;
    char *prompt = NULL, *branch = NULL, root[F_PATH], current[F_PATH], path[F_PATH], worktree[F_PATH], hash[65], prompt_hash[65];
    struct agent_stream stream = {0}; struct f_capture cap = {0};
    struct run_request request;
    bool invoked = false; int status = 1, live_fd = -1; size_t steering_bytes = 0;
    if (run_request_parse(argc, argv, &request)) goto invalid;
    profile = agent_profile(request.profile);
    if (!profile || !(prompt = prompt_read(request.prompt_path)) || !requires(profile, request.required) || task_json_hash(profile, hash)) goto invalid;
    probe = agent_probe(profile);
    if (!json_object_get_boolean(f_field(f_field(probe, "probed"), "executable_available")) ||
        !json_object_get_boolean(f_field(f_field(probe, "probed"), "invocation_help"))) goto invalid;
    if (request.preflight) { result = f_success("agent-preflight", json_object_get(probe)); goto done; }
    if (!limits_valid(&request) || !getcwd(worktree, sizeof(worktree)) || !run_head(&request, root, current, &branch)) goto invalid;
    stream.adapter = f_string(profile, "adapter"); stream.branch = branch; stream.instance = request.instance; stream.current_path = current;
    stream.events = json_object_new_array();
    if (agent_stop(&stream)) goto invalid;
    if (resume_session(profile, &request, worktree, hash, &stream, &prior) ||
        apply_steering(profile, &prompt, &stream, &steering_bytes)) goto invalid;
    /* File transport gets an immutable private copy, removed after execution. */
    if (f_path(path, sizeof(path), request.directory, ".agent-prompt") || f_write(path, prompt, strlen(prompt), false) || f_hash(path, prompt_hash)) goto invalid;
    values = json_object_new_object(); f_string_add(values, "prompt", prompt); f_string_add(values, "task_file", path);
    f_string_add(values, "session_id", stream.session);
    f_string_add(values, "input_dir", getenv("HYDRA_WORKFLOW_INPUTS_DIR")); f_string_add(values, "output_dir", getenv("HYDRA_WORKFLOW_OUTPUTS_DIR"));
    args = agent_arguments(profile, *request.resume_run ? "resume_argv" : "argv", values); if (!add_permissions(args, &request, &added)) { unlink(path); goto invalid; }
    /* Run exactly the probed executable, including a recorded off-PATH location. */
    json_object_array_put_idx(args, 0, json_object_new_string(f_string(probe, "executable_path")));
    record = json_object_new_object(); json_object_object_add(record, "schema_version", json_object_new_int(1));
    f_string_add(record, "profile", request.profile); f_string_add(record, "profile_sha256", hash); f_string_add(record, "instance_id", request.instance);
    f_string_add(record, "project_id", request.project); f_string_add(record, "head_id", request.head); f_string_add(record, "worktree", worktree);
    f_string_add(record, "prompt_sha256", prompt_hash); f_string_add(record, "state", "running");
    json_object_object_add(record, "probe", json_object_get(probe));
    json_object_object_add(record, "started_at", json_object_new_int64((int64_t)time(NULL)));
    if (*stream.session) f_string_add(record, "session_id", stream.session);
    record_permissions(record, added);
    record_model_configuration(record, profile, args);
    if (task_write_json(request.directory, "agent.json", record, false)) { unlink(path); goto invalid; }
    keep_output(&stream, !strcmp(request.retain_text, "1"));
    live_fd = live_stream_open(request.directory);
    invoked = invoke_agent(profile, args, prompt, (unsigned)strtoul(request.seconds_text, NULL, 10), &stream, &cap, live_fd);
    live_stream_close(live_fd, request.directory);
    unlink(path);
    deadline_marker(request.directory, &cap);
    status = run_status(&stream, &cap, invoked);
    if (!status && *request.answer_path && !write_answer(request.answer_path, &stream, &cap)) status = 125;
    if (!strcmp(request.retain_text, "1") && !retain_output(record, request.directory, root, &stream, &cap, &status)) goto invalid;
    json_object_object_add(record, "exit_status", json_object_new_int(status));
    f_string_add(record, "state", end_state(status, &cap, &stream));
    json_object_object_add(record, "finished_at", json_object_new_int64((int64_t)time(NULL)));
    record_events(record, &stream);
    json_object_object_add(record, "usage", json_object_get(stream.usage));
    record_model_observation(record, &stream);
    json_object_object_add(record, "observed", observations(&stream, &cap, invoked, *request.resume_run, status, steering_bytes, profile));
    agent_diagnose(record, &stream, &cap, status);

    if (*stream.session) f_string_add(record, "session_id", stream.session);
    json_object_object_add(record, "verification_passed", json_object_new_boolean(false));
    if (task_write_json(request.directory, "agent.json", record, true)) goto invalid;
    result = f_success("agent-run", json_object_get(record)); goto done;
invalid:
    result = f_error("agent-run", "capability_unavailable", "profile, prompt, required capability, current instance, exact resume evidence, or receipt storage is unavailable; inspect recorded execution before retrying");
done:
    free(prompt); free(branch); free(stream.answer); json_object_put(stream.events); json_object_put(stream.usage); json_object_put(stream.observation_error);
    json_object_put(profile); json_object_put(probe); json_object_put(record); json_object_put(values); json_object_put(args); json_object_put(added); json_object_put(prior); f_capture_free(&cap); return result;
}
