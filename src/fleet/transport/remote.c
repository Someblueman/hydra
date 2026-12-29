#include "fleet/support/json.h"
#include "fleet/support/shape.h"
#include "fleet/support/files.h"
#include "fleet/support/process_control.h"
#include "fleet/transport/remote.h"
#include "fleet/transport/shared.h"
#include "fleet/transport/standing.h"
#include "fleet/setup/setup.h"
#include "fleet/revocation/revocation.h"
#include "fleet/fleet.h"
#include <dirent.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
#include <termios.h>

bool f_target(const char *s) {
    if (!s || !isalnum((unsigned char)*s)) return false;
    for (; *s; s++) if (!isalnum((unsigned char)*s) && !strchr("_.-@:", *s)) return false;
    return true;
}

/* A disk that ignores letter case (the macOS default) opens build.json as
 * Build.json too. A name is the registration's own only as it is stored: a
 * revocation, for one, is recorded for that. */
bool f_remote_stored(const char *directory, const char *filename) {
    DIR *dir = opendir(directory); struct dirent *entry; bool found = false;
    if (!dir) return false;
    while (!found && (entry = readdir(dir))) found = !strcmp(entry->d_name, filename);
    closedir(dir); return found;
}
static int remote_path(char path[F_PATH], const char *name) {
    char dir[F_PATH], filename[160];
    if (!f_name(name) || strlen(name) >= 128 || f_path(dir, sizeof(dir), f_home, "fleet/remotes")) return -1;
    snprintf(filename, sizeof(filename), "%s.json", name);
    return f_path(path, F_PATH, dir, filename);
}
static char *remote_text(const char *name) {
    char path[F_PATH], directory[F_PATH], *file;
    if (remote_path(path, name) || f_copy(directory, sizeof(directory), path) || !(file = strrchr(directory, '/'))) return NULL;
    *file++ = '\0';
    return f_remote_stored(directory, file) ? f_read(path, 16384) : NULL;
}
static bool alias_target(json_object *value) { return f_target(f_text(value)); }
static bool alias_program(json_object *value) { const char *path = f_text(value); return *path == '/' || !strcmp(path, "hydra"); }
static bool alias_home(json_object *value) { const char *path = f_text(value); return !*path || *path == '/'; }
/* fleet/remotes/NAME.json. The name is the file's own and share is derived. */
static const struct f_member alias_members[] = {
    {.key = "schema_version", .kind = F_NUMBER, .least = 1, .most = 1},
    {.key = "target", .kind = F_TEXT, .fits = alias_target, .says = "must be an SSH destination", F_AT(struct f_remote, target)},
    {.key = "hydra", .kind = F_TEXT, .fits = alias_program, .says = "must be hydra or an absolute path", F_AT(struct f_remote, hydra)},
    {.key = "home", .kind = F_TEXT, .may_lack = true, .keep = true, .fits = alias_home, .says = "must be an absolute path", F_AT(struct f_remote, home)},
    {.key = "ssh_config", .kind = F_TEXT, .may_lack = true, F_AT(struct f_remote, ssh_config)},
    {.key = "principal", .kind = F_TEXT, .may_lack = true, F_AT(struct f_remote, principal)},
    {.key = "project", .kind = F_TEXT, .may_lack = true, F_AT(struct f_remote, project)},
    {.key = "accepted_host_key", .kind = F_TEXT, .may_lack = true, F_AT(struct f_remote, accepted_host_key)},
    {.key = "multiplex", .kind = F_FLAG, .may_lack = true, .keep = true, F_AT(struct f_remote, multiplex)},
    {.key = "separate_connections", .kind = F_FLAG, .may_lack = true, F_AT(struct f_remote, separate)},
    {.key = NULL}
};
static const struct f_shape alias_shape = {.members = alias_members};
int f_remote_load(const char *name, struct f_remote *remote) {
    char *text; json_object *obj; bool read;
    memset(remote, 0, sizeof(*remote));
    /* A revoked transport binding never loads: no operation, alias reuse,
     * endpoint change or source refresh can reach the host through it. */
    if (revocation_blocked("transport", name) || !(text = remote_text(name))) return -1;
    obj = f_parse(text); free(text);
    read = f_shape_read(obj, &alias_shape, remote, NULL) && !f_copy(remote->name, sizeof(remote->name), name);
    json_object_put(obj);
    remote->share = !remote->separate;
    return read ? 0 : -1;
}
int f_remote_save(const struct f_remote *remote) {
    char path[F_PATH], dir[F_PATH]; json_object *obj = f_shape_write(remote, &alias_shape); int status = -1;
    if (remote_path(path, remote->name) || f_path(dir, sizeof(dir), f_home, "fleet/remotes") || f_mkdirs(dir)) goto done;
    const char *text = json_object_to_json_string_ext(obj, JSON_C_TO_STRING_PLAIN);
    status = f_write(path, text, strlen(text), true);
done:
    json_object_put(obj); return status;
}
/* Enrollment never overwrites an existing alias, including one installed by
 * another actor after preflight. Identical duplicate publication is harmless.
 * f_write syncs the directory for a record it publishes; a record that was
 * already there is synced here before it is reported as published. */
static int sync_alias_directory(void) {
    char directory[F_PATH];
    return f_path(directory, sizeof(directory), f_home, "fleet/remotes") ? -1 : f_sync_dir(directory);
}
int f_remote_enrolled(const struct f_remote *remote, bool publish) {
    char path[F_PATH], dir[F_PATH]; json_object *expected = f_shape_write(remote, &alias_shape), *existing = NULL; int status = -1;
    bool written = false;
    if (remote_path(path, remote->name) || revocation_blocked("transport", remote->name)) goto done;
    if (f_load_json(path, 16384, &existing) != F_MISSING) {
        status = json_object_equal(existing, expected) ? 0 : -1; goto done;
    }
    if (!publish) { status = 0; goto done; }
    if (f_path(dir, sizeof(dir), f_home, "fleet/remotes") || f_mkdirs(dir)) goto done;
    const char *text = json_object_to_json_string_ext(expected, JSON_C_TO_STRING_PLAIN);
    if (!f_write(path, text, strlen(text), false)) { status = 0; written = true; }
    else { existing = f_read_json(path, 16384); status = json_object_equal(existing, expected) ? 0 : -1; }
done:
    if (!status && publish && !written) status = sync_alias_directory();
    json_object_put(existing); json_object_put(expected); return status;
}
json_object *f_remotes(void) {
    char path[F_PATH]; DIR *dir; struct dirent *entry; json_object *names = json_object_new_array();
    if (f_path(path, sizeof(path), f_home, "fleet/remotes") || !(dir = opendir(path))) return names;
    while ((entry = readdir(dir))) {
        char name[128]; size_t n = strlen(entry->d_name);
        if (n <= 5 || n - 5 >= sizeof(name) || strcmp(entry->d_name + n - 5, ".json")) continue;
        memcpy(name, entry->d_name, n - 5); name[n - 5] = '\0';
        if (f_name(name)) json_object_array_add(names, json_object_new_string(name));
    }
    closedir(dir); return names;
}
/* --multiplex or --no-multiplex; false for any other option. */
static bool sharing_option(struct f_remote *remote, const char *option) {
    bool separate = !strcmp(option, "--no-multiplex");
    if (!separate && strcmp(option, "--multiplex")) return false;
    remote->multiplex = !separate; remote->separate = separate; return true;
}
/* Parses `remote add` options after NAME and DEST; NULL on success. */
static json_object *alias_options(struct f_remote *remote, int argc, char **argv) {
    int i;
    for (i = 3; i < argc; i++) {
        if ((!strcmp(argv[i], "--hydra") || !strcmp(argv[i], "--home") || !strcmp(argv[i], "--ssh-config")) && i + 1 < argc && argv[i+1][0] == '/') {
            char *dst = !strcmp(argv[i], "--home") ? remote->home : !strcmp(argv[i], "--ssh-config") ? remote->ssh_config : remote->hydra;
            if (f_copy(dst, F_PATH, argv[++i])) return f_error("remote", "invalid_input", "path is too long");
        } else if (!sharing_option(remote, argv[i])) return f_error("remote", "invalid_input", "unknown or missing alias option");
    }
    return NULL;
}
/* An alias that is replaced or removed leaves no connection for later calls
 * and no record of how its host did. */
static void retire_connection(const char *name) {
    struct f_remote previous;
    if (!f_remote_load(name, &previous)) f_shared_close(&previous);
    f_standing_forget(name);
}
#define ADD_PROBE_SECONDS 5U
/* Records the key of the host an alias is about to name, seen over a
 * connection of its own, and refuses a revoked host. A host that does not
 * answer is still added, without a key, while no alias is revoked. */
static json_object *alias_host_key(struct f_remote *remote) {
    struct f_remote probe = *remote; struct f_capture cap = {0}; json_object *error; char *peer = NULL; bool verified;
    probe.multiplex = false;
    if (!f_ssh(&probe, "exit 0", NULL, 0, ADD_PROBE_SECONDS, false, &cap)) peer = f_peer_from_log(cap.log);
    verified = peer && strcmp(f_transport_code(&cap), "host_key_failed");
    f_capture_free(&cap);
    error = revocation_key_error("remote", peer);
    if (!error && verified) f_copy(remote->accepted_host_key, sizeof(remote->accepted_host_key), peer);
    free(peer);
    return error;
}
json_object *f_remote_cli(int argc, char **argv) {
    struct f_remote remote; char path[F_PATH]; json_object *error, *data;
    memset(&remote, 0, sizeof(remote));
    /* A revoked alias name cannot be reused by add or by a new guided setup. */
    if (argc >= 2 && (!strcmp(argv[0], "add") || setup_command(argv[0])) && f_name(argv[1]) && revocation_blocked("transport", argv[1]))
        return revocation_error("remote", "transport", argv[1]);
    /* Guided setup and its step commands share one private state machine. */
    if (argc >= 1 && setup_command(argv[0])) return setup_cli(argc, argv);
    if (argc == 1 && !strcmp(argv[0], "list")) return f_success("remote-list", f_remotes());
    if (argc == 2 && !strcmp(argv[0], "remove") && !remote_path(path, argv[1])) {
        char directory[F_PATH]; bool synced = false;
        retire_connection(argv[1]);
        if (unlink(path)) return f_error("remote", "io_failed", "cannot remove remote alias");
        /* The alias is gone; a removal that cannot be synced may come back. */
        if (!f_copy(directory, sizeof(directory), path) && strrchr(directory, '/')) { *strrchr(directory, '/') = '\0'; synced = !f_sync_dir(directory); }
        if (!synced) return f_error("remote", "io_failed", "the remote alias was removed but its directory could not be synced; check the alias list");
        return f_success("remote-remove", json_object_new_object());
    }
    if (argc < 3 || strcmp(argv[0], "add") || !f_name(argv[1]) || !f_target(argv[2]) ||
        f_copy(remote.name, sizeof(remote.name), argv[1]) || f_copy(remote.target, sizeof(remote.target), argv[2]))
        return f_error("remote", "invalid_input", "remote add NAME [USER@]SSH_ALIAS [--hydra /path] [--home /path] [--ssh-config /path] [--no-multiplex]");
    f_copy(remote.hydra, sizeof(remote.hydra), "hydra");
    if ((error = alias_options(&remote, argc, argv)) || (error = alias_host_key(&remote))) return error;
    retire_connection(remote.name);
    if (f_remote_save(&remote)) return f_error("remote", "io_failed", "cannot store alias");
    data = json_object_new_object();
    if (remote.accepted_host_key[0]) f_string_add(data, "accepted_host_key", remote.accepted_host_key);
    return f_success("remote-add", data);
}
/* Whether the session got past the login: OpenSSH's exit status for its own
 * failures is 255, and its log says when a login succeeded. After that the text
 * on standard error is the remote command's and says nothing about the login. */
static bool logged_in(const struct f_capture *cap) {
    return cap->status != 255 || cap->shared_peer[0] || (cap->log && strstr(cap->log, "Authenticated to "));
}
static const char *login_code(const struct f_capture *cap) {
    if (strstr(cap->err, "Host key verification failed") || strstr(cap->err, "REMOTE HOST IDENTIFICATION HAS CHANGED")) return "host_key_failed";
    if (strstr(cap->err, "Permission denied") || strstr(cap->err, "Authentication failed")) return "authentication_failed";
    return NULL;
}
const char *f_transport_code(const struct f_capture *cap) {
    const char *code;
    if (f_stopped) return "cancelled";
    if (cap->timeout || strstr(cap->err, "Connection timed out") || strstr(cap->err, "Operation timed out")) return "timeout";
    if (!logged_in(cap) && (code = login_code(cap))) return code;
    if (cap->status == 255) return "offline";
    if (cap->status == 125) return "output_limit";
    return "remote_failed";
}
/* ssh -v/-vv chatter and success banners that never explain a failure. */
static bool ssh_noise(const char *line, size_t length) {
    static const char *const prefixes[] = {
        "debug", "OpenSSH_", "Authenticated to ", "Transferred: ", "Bytes per second", "Warning: Permanently added",
        "Pseudo-terminal will not", "Shared connection to ", "Exit status "
    };
    size_t i;
    if (!length) return true;
    /* "Connection to HOST closed." ends a normal session; "... closed by
     * remote host." does not. */
    if (!strncmp(line, "Connection to ", 14) && length > 8 && !strncmp(line + length - 8, " closed.", 8)) return true;
    for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (length >= strlen(prefixes[i]) && !strncmp(line, prefixes[i], strlen(prefixes[i]))) return true;
    return false;
}
void f_ssh_reason(const char *err, char *out, size_t size) {
    const char *line = err, *best = NULL; size_t best_length = 0, i, n;
    if (!size) return;
    out[0] = '\0';
    while (line && *line) {
        size_t length = strcspn(line, "\r\n");
        if (!ssh_noise(line, length)) { best = line; best_length = length; }
        line += length;
        line += strspn(line, "\r\n");
    }
    if (!best) return;
    for (i = 0, n = 0; i < best_length && n + 1 < size; i++)
        out[n++] = (unsigned char)best[i] < 0x20 || best[i] == 0x7f ? '?' : best[i];
    out[n] = '\0';
}
void f_fingerprint_after(const char *text, const char *marker, char out[256]) {
    const char *start = text ? strstr(text, marker) : NULL, *end;
    out[0] = '\0';
    if (!start || !(start = strstr(start, "SHA256:"))) return;
    end = start + 7;
    while (*end && strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=", *end)) end++;
    if (end == start + 7 || end - start >= 256) return;
    memcpy(out, start, (size_t)(end - start)); out[end - start] = '\0';
}
/* The first host key line OpenSSH itself logged. Only a whole debug line
 * counts: the peer chooses its version string and banner, and either could
 * quote the marker. A host certificate is logged by the key it certifies. */
char *f_peer_from_log(const char *text) {
    static const char *const markers[] = {"debug1: Server host key: ", "debug1: Server host certificate: "};
    const char *line = text; char peer[256]; size_t i;
    while (line && *line) {
        for (i = 0; i < sizeof(markers) / sizeof(markers[0]); i++) {
            if (strncmp(line, markers[i], strlen(markers[i]))) continue;
            f_fingerprint_after(line, markers[i], peer);
            return peer[0] ? strdup(peer) : NULL;
        }
        line = strchr(line, '\n');
        if (line) line++;
    }
    return NULL;
}
/* The host key of one captured session, from OpenSSH's own log. A session on a
 * shared connection logs none; its key is the one that connection checked. */
static char *captured_peer(const struct f_capture *cap) {
    char *peer = f_peer_from_log(cap->log);
    return peer || !cap->shared_peer[0] ? peer : strdup(cap->shared_peer);
}
static void response_peer(json_object *result, const struct f_remote *remote, const struct f_capture *cap) {
    json_object *data = f_field(result, "data"); char *log = NULL, *peer = NULL;
    if (!json_object_is_type(data, json_type_object)) return;
    /* Remote JSON cannot supply transport identity. Only a local SSH diagnostic
     * or the authenticated master required by this call may provide it. */
    json_object_object_del(data, "peer_fingerprint");
    if (remote->require_existing_master && remote->peer_fingerprint[0]) peer = strdup(remote->peer_fingerprint);
    else {
        if (remote->ssh_log[0]) log = f_read(remote->ssh_log, 131072);
        peer = remote->ssh_log[0] ? f_peer_from_log(log) : captured_peer(cap);
    }
    if (peer) f_string_add(data, "peer_fingerprint", peer);
    free(peer); free(log);
}
bool f_response_valid(json_object *result) {
    json_object *error = f_field(result, "error");
    if (!json_object_is_type(f_field(result, "ok"), json_type_boolean) ||
        !f_number_is(result, "schema_version", 1) || !f_string(result, "command")) return false;
    if (json_object_get_boolean(f_field(result, "ok"))) return json_object_is_type(f_field(result, "data"), json_type_object);
    return f_string(error, "code") && f_string(error, "message") && f_string(error, "recovery");
}
/* One answer of a completed session, from its text. status is the exit
 * status that belongs to this answer: a successful answer from a command
 * that did not exit 0 is not believed. */
static json_object *judged_answer(const struct f_remote *remote, const struct f_capture *cap, const char *text, int status, bool *lost) {
    json_object *result;
    result = f_parse(text);
    if (result && status && json_object_get_boolean(f_field(result, "ok"))) { json_object_put(result); result = NULL; }
    *lost = !f_response_valid(result);
    if (*lost) {
        json_object_put(result);
        result = f_error("fleet", cap->status ? f_transport_code(cap) : "invalid_response", cap->err[0] ? cap->err : "missing or invalid fleet response");
    } else if (json_object_get_boolean(f_field(result, "ok"))) {
        response_peer(result, remote, cap);
    }
    return result;
}
static json_object *session_answer(const struct f_remote *remote, const struct f_capture *cap, const char *text, int status) {
    bool lost;
    return judged_answer(remote, cap, text, status, &lost);
}
/* The receiver command for one request on standard input. With a handshake
 * first, the same session answers a handshake request (given on the command
 * line, so standard input still carries only the caller's request) and then,
 * if that command exited 0, the request: two lines of output. A receiver
 * without Hydra fails at the first command exactly as it does alone. between
 * (NULL: none) is one more request answered after the handshake, also given
 * on the command line: three lines. */
#define SERVE_COMMAND (F_PATH * 8 + 128)
#define SESSION_COMMAND (SERVE_COMMAND * 3 + 1024)
static int compose_serve(const struct f_remote *remote, char *serve) {
    char *exe = f_quote(remote->hydra), *home = f_quote(remote->home); int n = -1;
    if (exe && home) {
        n = snprintf(serve, SERVE_COMMAND, "env LC_ALL=C %s%s %s fleet serve", remote->home[0] ? "HYDRA_HOME=" : "", remote->home[0] ? home : "", exe);
        if (n < 0 || n >= SERVE_COMMAND) n = -1;
    }
    free(exe); free(home);
    return n;
}
static int compose_session(char *command, size_t size, bool handshake_first, const char *serve, const char *middle) {
    if (!handshake_first) return snprintf(command, size, "%s", serve);
    if (!middle) return snprintf(command, size, "printf '%%s' '{\"protocol\":%d,\"action\":\"handshake\"}' | %s && %s", F_PROTOCOL, serve, serve);
    return snprintf(command, size, "printf '%%s' '{\"protocol\":%d,\"action\":\"handshake\"}' | %s && printf '%%s' %s | %s && %s",
                    F_PROTOCOL, serve, middle, serve, serve);
}
static int serve_command(const struct f_remote *remote, bool handshake_first, const char *between, char *command, size_t size) {
    char *serve = malloc(SERVE_COMMAND), *middle = between ? f_quote(between) : NULL; int n = -1;
    if (serve && (!between || middle) && compose_serve(remote, serve) >= 0)
        n = compose_session(command, size, handshake_first, serve, middle);
    free(serve); free(middle);
    return n >= 0 && (size_t)n < size ? 0 : -1;
}
json_object *f_request_measured(const struct f_remote *remote, json_object *request, unsigned seconds,
                                 size_t *request_bytes, size_t *response_bytes, bool *request_complete) {
    struct f_capture cap = {0}; json_object *result = NULL;
    char *command = malloc(SERVE_COMMAND);
    const char *input = json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN);
    if (request_bytes) *request_bytes = 0;
    if (response_bytes) *response_bytes = 0;
    if (request_complete) *request_complete = false;
    if (!command || serve_command(remote, false, NULL, command, SERVE_COMMAND) ||
        f_ssh(remote, command, input, strlen(input), seconds, false, &cap)) goto done;
    if (response_bytes) *response_bytes = cap.out_bytes;
    if (request_bytes) *request_bytes = cap.in_bytes;
    if (request_complete) *request_complete = cap.measurement_complete;
    result = session_answer(remote, &cap, cap.out, cap.status);
 done:
    free(command); f_capture_free(&cap);
    return result ? result : f_error("fleet", "transport_failed", "cannot start SSH transport");
}
json_object *f_request_inline(const struct f_remote *remote, json_object *request, unsigned seconds) {
    struct f_capture cap = {0}; json_object *result = NULL; char *command = malloc(SESSION_COMMAND), *serve = malloc(SERVE_COMMAND);
    char *quoted = f_quote(json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN));
    if (command && serve && quoted && compose_serve(remote, serve) >= 0 && !f_format(command, SESSION_COMMAND, "printf '%%s' %s | %s", quoted, serve) &&
        !f_ssh(remote, command, "", 0, seconds, false, &cap)) result = session_answer(remote, &cap, cap.out, cap.status);
    free(command); free(serve); free(quoted); f_capture_free(&cap);
    return result ? result : f_error("fleet", "transport_failed", "cannot start SSH transport");
}
json_object *f_request_change(const struct f_remote *remote, json_object *request, unsigned seconds, bool *lost) {
    struct f_capture cap = {0}; json_object *result = NULL;
    char *command = malloc(SERVE_COMMAND);
    const char *input = json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN);
    *lost = false;
    if (command && !serve_command(remote, false, NULL, command, SERVE_COMMAND) &&
        !f_ssh(remote, command, input, strlen(input), seconds, false, &cap)) result = judged_answer(remote, &cap, cap.out, cap.status, lost);
    free(command); f_capture_free(&cap);
    return result ? result : f_error("fleet", "transport_failed", "cannot start SSH transport");
}
json_object *f_request(const struct f_remote *remote, json_object *request, unsigned seconds) {
    return f_request_measured(remote, request, seconds, NULL, NULL, NULL);
}
/* The session of f_request_observed, with between (NULL: none) answered
 * after the handshake: *between_answer is then its answer, or NULL when the
 * session did not get that far. */
/* The answers of a completed session, one line each: the handshake, then
 * the between request (when asked) and the request. Each answer is one line:
 * plain JSON holds no raw newline. The session's exit status is that of its
 * last command. A line that was ended is the whole answer of a command the
 * session got past, so it is judged on its own; one that was not ended is
 * judged with the status of the session, as a session of its own would be. */
/* The between answer, from the line after the handshake's; *line moves to
 * the next one. False when that command failed: the request was not asked. */
static bool between_replied(const struct f_remote *remote, const struct f_capture *cap, char **line, json_object **answer) {
    char *last = *line ? strchr(*line, '\n') : NULL;
    if (last) *last++ = '\0';
    *answer = session_answer(remote, cap, *line ? *line : "", last ? 0 : cap->status);
    *line = last;
    return json_object_get_boolean(f_field(*answer, "ok"));
}
static json_object *session_replies(const struct f_remote *remote, const struct f_capture *cap, char *out, bool has_between,
                                    json_object **handshake, json_object **between_answer) {
    char *line = strchr(out, '\n');
    if (line) *line++ = '\0';
    *handshake = session_answer(remote, cap, out, line ? 0 : cap->status);
    if (!json_object_get_boolean(f_field(*handshake, "ok"))) return NULL;
    if (has_between && !between_replied(remote, cap, &line, between_answer)) return NULL;
    return session_answer(remote, cap, line ? line : "", cap->status);
}
static json_object *observed_session(const struct f_remote *remote, json_object *between, json_object *request,
                                     unsigned connect_seconds, unsigned seconds, json_object **handshake, json_object **between_answer) {
    struct f_capture cap = {0}; json_object *result = NULL;
    char *command = malloc(SESSION_COMMAND);
    const char *input = json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN);
    *handshake = NULL;
    if (between_answer) *between_answer = NULL;
    if (!command || serve_command(remote, true, between ? json_object_to_json_string_ext(between, JSON_C_TO_STRING_PLAIN) : NULL, command, SESSION_COMMAND) ||
        f_ssh_bounded(remote, command, input, strlen(input), connect_seconds, seconds, &cap))
        *handshake = f_error("fleet", "transport_failed", "cannot start SSH transport");
    else
        result = session_replies(remote, &cap, cap.out, between != NULL, handshake, between_answer);
    free(command); f_capture_free(&cap);
    return result;
}
json_object *f_request_observed(const struct f_remote *remote, json_object *request, unsigned connect_seconds, unsigned seconds,
                                json_object **handshake) {
    json_object *result = observed_session(remote, NULL, request, connect_seconds, seconds, handshake, NULL);
    /* Without a handshake there is no second answer: the request's answer
     * is the handshake's failure. */
    return result ? result : f_parse(json_object_to_json_string_ext(*handshake, JSON_C_TO_STRING_PLAIN));
}
/* Hydra 2.x to 5.x all speak fleet protocol 1 over state 2; features are
 * negotiated by capability, not by version. */
bool f_handshake_compatible(json_object *data) {
    const char *version = f_string(data, "hydra_version");
    return f_number_is(data, "fleet_protocol", F_PROTOCOL) && f_number_is(data, "state_schema", 2) &&
        f_number_is(data, "event_schema", 1) && f_number_is(data, "json_schema", 1) &&
        version && (!strncmp(version, "2.", 2) || !strncmp(version, "3.", 2) || !strncmp(version, "4.", 2) ||
        !strncmp(version, "5.", 2)) &&
        json_object_is_type(f_field(data, "capabilities"), json_type_array);
}
json_object *f_handshake_judged(const struct f_remote *remote, json_object *handshake) {
    if (json_object_get_boolean(f_field(handshake, "ok")) && !f_handshake_compatible(f_field(handshake, "data"))) {
        json_object_put(handshake); handshake = f_error("fleet", "version_mismatch", "remote Hydra or fleet protocol is incompatible");
    }
    f_string_add(handshake, "host", remote->name); return handshake;
}
bool f_advertises(json_object *handshake, const char *capability) {
    return f_json_listed(f_field(f_field(handshake, "data"), "capabilities"), capability);
}
json_object *f_request_if_capable(const struct f_remote *remote, const char *capability, json_object *request,
                                  unsigned connect_seconds, unsigned seconds) {
    json_object *handshake = NULL, *answer = f_request_observed(remote, request, connect_seconds, seconds, &handshake);
    handshake = f_handshake_judged(remote, handshake);
    if (!json_object_get_boolean(f_field(handshake, "ok")) || !f_advertises(handshake, capability)) { json_object_put(answer); answer = NULL; }
    json_object_put(handshake); return answer;
}
/* The rest of f_observe's judgment, for a receiver whose handshake (borrowed)
 * was judged good: res, which this takes over, or capability_unavailable when
 * the handshake does not advertise the action, whatever the receiver
 * answered to it. */
json_object *f_observation_judged(const struct f_remote *remote, const char *action, json_object *handshake, json_object *res) {
    if (!f_advertises(handshake, action)) { json_object_put(res); res = f_error("fleet", "capability_unavailable", "remote lacks required capability"); }
    if (!strcmp(action, "list") && json_object_get_boolean(f_field(res, "ok")) && !json_object_is_type(f_field(f_field(res, "data"), "heads"), json_type_array)) {
        json_object_put(res); res = f_error("fleet", "invalid_response", "snapshot heads must be an array");
    }
    f_string_add(res, "host", remote->name); return res;
}
json_object *f_observation_request(const char *action) {
    json_object *req = json_object_new_object();
    json_object_object_add(req, "protocol", json_object_new_int(F_PROTOCOL)); f_string_add(req, "action", action);
    return req;
}
/* Every action observed here only reads on the receiver (handshake, list,
 * overview, doctor), so the handshake and the action share one SSH session
 * (f_request_observed). The answer is judged as before: a failed handshake
 * is returned as it is, an incompatible receiver is version_mismatch, and an
 * action the receiver does not advertise is capability_unavailable whatever
 * the receiver answered to it. */
json_object *f_observe(const struct f_remote *remote, const char *action, unsigned seconds) {
    json_object *req = f_observation_request(action), *res = NULL, *handshake = NULL;
    if (!strcmp(action, "handshake")) { res = f_handshake_judged(remote, f_request(remote, req, seconds)); json_object_put(req); return res; }
    res = f_request_observed(remote, req, seconds, seconds, &handshake); json_object_put(req);
    handshake = f_handshake_judged(remote, handshake);
    if (!json_object_get_boolean(f_field(handshake, "ok"))) { json_object_put(res); return handshake; }
    res = f_observation_judged(remote, action, handshake, res);
    json_object_put(handshake); return res;
}
json_object *f_observe_pair(const struct f_remote *remote, const char *first, const char *action, unsigned seconds, json_object **first_result, bool *refreshes) {
    json_object *between = f_observation_request(first), *req = f_observation_request(action), *handshake = NULL, *answer = NULL, *res;
    *refreshes = false;
    res = observed_session(remote, between, req, seconds, seconds, &handshake, &answer);
    json_object_put(between); json_object_put(req);
    handshake = f_handshake_judged(remote, handshake);
    if (!json_object_get_boolean(f_field(handshake, "ok"))) {
        json_object_put(res); json_object_put(answer);
        *first_result = f_parse(json_object_to_json_string_ext(handshake, JSON_C_TO_STRING_PLAIN));
        return handshake;
    }
    *refreshes = f_advertises(handshake, "refresh");
    *first_result = f_observation_judged(remote, first, handshake, answer);
    /* A first action that failed ended the session before the second was
     * asked; it is asked in a session of its own, as it used to be. */
    res = res ? f_observation_judged(remote, action, handshake, res) : f_observe(remote, action, seconds);
    json_object_put(handshake); return res;
}

static int ssh_control(const struct f_remote *remote, char socket[F_PATH]) {
    char dir[F_PATH];
    if (remote->control_path[0]) return snprintf(socket, F_PATH, "ControlPath=%s", remote->control_path) >= F_PATH ? -1 : 0;
    if (f_path(dir, sizeof(dir), f_home, "fleet/sockets") || f_mkdirs(dir)) return -1;
    return snprintf(socket, F_PATH, "ControlPath=%s/%%C", dir) >= F_PATH ? -1 : 0;
}
static void ssh_options(const struct f_remote *remote, char **argv, size_t *count) {
    const struct { const char *flag; const char *value; } options[] = {
        {"-E", remote->ssh_log}, {"-F", remote->ssh_config}, {"-l", remote->principal}
    };
    size_t i;
    for (i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        if (!options[i].value[0]) continue;
        argv[(*count)++] = (char *)options[i].flag; argv[(*count)++] = (char *)options[i].value;
    }
}
/* The options that decide which connection a call travels on: the alias's
 * shared one, a private master (enrollment) or a login of its own. */
static int master_options(const struct f_remote *remote, const struct f_shared *shared, char socket[F_PATH], char **argv, size_t *count) {
    size_t n = *count; bool own = remote->multiplex && !remote->share;
    if (own ? ssh_control(remote, socket) : f_format(socket, F_PATH, "ControlPath=%s", shared->mode == F_SHARED_NONE ? "none" : shared->path)) return -1;
    argv[n++] = "-o"; argv[n++] = (own && !remote->require_existing_master) || shared->mode == F_SHARED_OPEN ? "ControlMaster=auto" : "ControlMaster=no";
    if (own || shared->mode != F_SHARED_NONE) { argv[n++] = "-o"; argv[n++] = "ControlPersist=60"; }
    argv[n++] = "-o"; argv[n++] = socket;
    if (own && remote->require_existing_master) { argv[n++] = "-o"; argv[n++] = "ProxyCommand=false"; }
    *count = n; return 0;
}
/* Builds the strict SSH argv shared by captured and terminal sessions. The
 * option buffers are caller-owned and must outlive argv. Keepalives end a
 * connection that lost its network after about 30 seconds. Hydra either runs
 * its own master (transport/shared.h) or none: a user ControlMaster/ControlPersist
 * from ~/.ssh/config is never started (its daemonized master would hold a
 * captured pipe) nor reused (a reused master skips host-key verification
 * and the peer fingerprint Hydra reads from the -vv log). */
static int ssh_argv(const struct f_remote *remote, const struct f_shared *shared, const char *command, unsigned seconds, bool tty, bool verbose,
                    char *argv[48], char timeout[64], char socket[F_PATH]) {
    size_t n = 0;
    if (remote->require_existing_master && (!remote->control_path[0] || !remote->peer_fingerprint[0])) return -1;
    snprintf(timeout, 64, "ConnectTimeout=%u", seconds);
    argv[n++] = "ssh"; argv[n++] = tty ? "-t" : "-T";
    if (verbose) argv[n++] = "-vv";
    ssh_options(remote, argv, &n);
    argv[n++] = "-o"; argv[n++] = "BatchMode=yes";
    argv[n++] = "-o"; argv[n++] = "StrictHostKeyChecking=yes";
    argv[n++] = "-o"; argv[n++] = timeout;
    argv[n++] = "-o"; argv[n++] = "ServerAliveInterval=10";
    argv[n++] = "-o"; argv[n++] = "ServerAliveCountMax=3";
    if (master_options(remote, shared, socket, argv, &n)) return -1;
    argv[n++] = (char *)remote->target; argv[n++] = (char *)command; argv[n] = NULL;
    return 0;
}
/* err becomes what OpenSSH logged followed by the child's own stderr. */
static int join_log(struct f_capture *cap) {
    size_t length = strlen(cap->log); char *joined = malloc(length + cap->err_bytes + 1);
    if (!joined) return -1;
    memcpy(joined, cap->log, length); memcpy(joined + length, cap->err, cap->err_bytes + 1);
    free(cap->err); cap->err = joined; cap->err_bytes += length;
    return 0;
}
static int run_session(const struct f_remote *remote, const struct f_shared *shared, const char *command, const char *input, size_t size,
                       unsigned connect_seconds, unsigned seconds, struct f_capture *cap, struct f_control *control) {
    char timeout[64], socket[F_PATH]; char *argv[48];
    if (ssh_argv(remote, shared, command, connect_seconds, false, true, argv, timeout, socket)) return -1;
    return f_run_controlled(argv, input, size, seconds, cap, control);
}
/* Runs a captured session with a log file of its own. On standard error a
 * ProxyJump client's log, with the jump host's key, comes before this one's,
 * and the remote command can write anything; neither reaches this file. */
static int run_logged(const struct f_remote *remote, const struct f_shared *shared, const char *command, const char *input, size_t size,
                      unsigned connect_seconds, unsigned seconds, struct f_capture *cap, struct f_control *control) {
    char path[] = "/tmp/hydra-ssh-log.XXXXXX"; struct f_remote logged = *remote; int fd = mkstemp(path), status = -1;
    if (fd < 0) return -1;
    close(fd);
    if (!f_copy(logged.ssh_log, sizeof(logged.ssh_log), path) &&
        !run_session(&logged, shared, command, input, size, connect_seconds, seconds, cap, control)) {
        cap->log = f_read(path, F_LIMIT);
        status = cap->log ? join_log(cap) : 0;
    }
    unlink(path);
    return status;
}
/* A captured session whose connection and whole run have separate bounds. */
int f_ssh_bounded(const struct f_remote *remote, const char *command, const char *input, size_t size,
                  unsigned connect_seconds, unsigned seconds, struct f_capture *cap) {
    struct f_shared shared; int status;
    f_shared_begin(remote, true, &shared);
    /* The call that opens the master can leave it holding standard error. */
    struct f_control control = {.log_fd = {-1, -1}, .detaches = shared.mode == F_SHARED_OPEN};
    status = (remote->ssh_log[0] ? run_session : run_logged)(remote, &shared, command, input, size, connect_seconds, seconds, cap, &control);
    (void)f_copy(cap->shared_peer, sizeof(cap->shared_peer), shared.peer);
    f_shared_end(remote, &shared, cap);
    return status;
}
int f_ssh(const struct f_remote *remote, const char *command, const char *input,
          size_t size, unsigned seconds, bool tty, struct f_capture *cap) {
    char timeout[64], socket[F_PATH]; char *argv[48]; struct f_shared shared;
    if (!tty) return f_ssh_bounded(remote, command, input, size, seconds, seconds, cap);
    f_shared_begin(remote, false, &shared);
    if (!ssh_argv(remote, &shared, command, seconds, true, true, argv, timeout, socket)) execvp("ssh", argv);
    return -1;
}
static void interactive_child(char *const argv[]) {
    const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE};
    size_t i;
    for (i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) signal(signals[i], SIG_DFL);
    execvp("ssh", argv);
    _exit(127);
}
static int wait_child(pid_t pid, int *status) {
    for (;;) {
        if (waitpid(pid, status, 0) == pid) return 0;
        if (errno != EINTR) return -1;
    }
}
int f_ssh_interactive(const struct f_remote *remote, const char *command, unsigned seconds, int *exit_status) {
    char timeout[64], socket[F_PATH]; char *argv[48]; struct termios saved; struct f_shared shared;
    bool terminal = isatty(STDIN_FILENO) && !tcgetattr(STDIN_FILENO, &saved);
    pid_t pid; int status = 0, waited;
    *exit_status = -1;
    f_shared_begin(remote, false, &shared);
    if (ssh_argv(remote, &shared, command, seconds, true, remote->ssh_log[0] != '\0', argv, timeout, socket)) return -1;
    fflush(stdout); fflush(stderr);
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) interactive_child(argv);
    waited = wait_child(pid, &status);
    if (terminal) (void)tcsetattr(STDIN_FILENO, TCSADRAIN, &saved);
    if (waited) return -1;
    if (WIFSIGNALED(status)) *exit_status = 128 + WTERMSIG(status);
    else if (WIFEXITED(status)) *exit_status = WEXITSTATUS(status);
    if (f_stopped && *exit_status != 0) *exit_status = 128 + (int)f_stopped;
    return 0;
}
char *f_peer_fingerprint(struct f_remote *remote, unsigned seconds) {
    char directory[] = "/tmp/hydra-enroll-ssh.XXXXXX"; json_object *request, *response; char *peer = NULL;
    if (remote->multiplex) {
        if (!mkdtemp(directory)) return NULL;
        if (f_path(remote->control_path, sizeof(remote->control_path), directory, "master") ||
            f_path(remote->ssh_log, sizeof(remote->ssh_log), directory, "peer.log")) { rmdir(directory); return NULL; }
    }
    request = json_object_new_object(); json_object_object_add(request, "protocol", json_object_new_int(F_PROTOCOL));
    f_string_add(request, "action", "handshake"); response = f_request(remote, request, seconds);
    if (json_object_get_boolean(f_field(response, "ok")) && f_string(f_field(response, "data"), "peer_fingerprint")) {
        peer = strdup(f_string(f_field(response, "data"), "peer_fingerprint"));
        if (peer && !f_copy(remote->peer_fingerprint, sizeof(remote->peer_fingerprint), peer)) remote->require_existing_master = remote->multiplex;
    }
    json_object_put(response); json_object_put(request); return peer;
}
void f_peer_close(struct f_remote *remote) {
    struct f_capture cap = {0}; char directory[F_PATH], *slash;
    if (!remote->control_path[0]) return;
    char *argv[] = {"ssh", "-F", remote->ssh_config[0] ? remote->ssh_config : "/dev/null", "-S", remote->control_path, "-O", "exit", remote->target, NULL};
    (void)f_run(argv, NULL, 0, 3, &cap); f_capture_free(&cap);
    if (!f_copy(directory, sizeof(directory), remote->control_path) && (slash = strrchr(directory, '/'))) {
        *slash = '\0'; unlink(remote->control_path); unlink(remote->ssh_log); rmdir(directory);
    }
    remote->control_path[0] = '\0'; remote->ssh_log[0] = '\0'; remote->peer_fingerprint[0] = '\0'; remote->require_existing_master = false;
}
/* Adds one "key value" line of ssh -G output; the first occurrence wins. */
static void config_line(json_object *out, char *line) {
    char *space = strchr(line, ' ');
    if (!space || space == line) return;
    *space = '\0';
    if (!f_field(out, line)) f_string_add(out, line, space + 1);
}
json_object *f_ssh_query_config(const struct f_remote *remote, unsigned seconds) {
    struct f_capture cap = {0}; char *argv[12], *line, *save = NULL; size_t n = 0; json_object *out = NULL;
    argv[n++] = "ssh"; argv[n++] = "-G";
    if (remote->ssh_config[0]) { argv[n++] = "-F"; argv[n++] = (char *)remote->ssh_config; }
    if (remote->principal[0]) { argv[n++] = "-l"; argv[n++] = (char *)remote->principal; }
    argv[n++] = "--"; argv[n++] = (char *)remote->target; argv[n] = NULL;
    if (!f_run(argv, NULL, 0, seconds, &cap) && !cap.status && cap.out) {
        out = json_object_new_object();
        for (line = strtok_r(cap.out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) config_line(out, line);
    }
    f_capture_free(&cap);
    return out;
}
