#define _XOPEN_SOURCE 700
#include "fleet/away/away.h"
#include "fleet/agent/agent.h"
#include "fleet/plan/plan.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/task/task.h"
#include "fleet/transport/server.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The receiving side: what this host can do for a plan, the commits it lacks,
 * and the plan's run, which lib/plan_away.sh starts and reads. What was sent
 * for a plan stays in $HYDRA_HOME/fleet/away/<id>. */

#define AWAY_NAME "fleet-away"
#define AWAY_COMMITS 128U

static json_object *refuse(const char *code, const char *message) { return f_error(AWAY_NAME, code, message); }

static bool has_commit(const char *project, const char *commit) {
    char object[80];
    char *argv[] = {"cat-file", "-e", object, NULL};
    if (!task_hex(commit, 40) && !task_hex(commit, 64)) return false;
    return !f_format(object, sizeof(object), "%s^{commit}", commit) && !task_git_ok(project, argv);
}
/* The registered checkout that holds one of the commits a project began with. */
static bool project_of(json_object *roots, char path[F_PATH]) {
    json_object *handshake = f_handshake(), *projects = f_field(f_field(handshake, "data"), "projects");
    bool found = false;
    for (size_t i = 0; !found && i < away_length(projects); i++) {
        const char *root = f_string(json_object_array_get_idx(projects, i), "path");
        for (size_t k = 0; root && !found && k < away_length(roots); k++)
            found = has_commit(root, f_text(json_object_array_get_idx(roots, k))) && !f_copy(path, F_PATH, root);
    }
    json_object_put(handshake);
    return found;
}

static bool on_path(const char *tool) {
    const char *path = getenv("PATH");
    char directory[F_PATH], file[F_PATH];
    if (strchr(tool, '/')) return true; /* A file of the project, or named in full. */
    while (path && *path) {
        size_t length = strcspn(path, ":");
        if (length && length < sizeof(directory)) {
            memcpy(directory, path, length); directory[length] = '\0';
            if (!f_path(file, sizeof(file), directory, tool) && !access(file, X_OK)) return true;
        }
        path += length; path += *path == ':';
    }
    return false;
}
static bool agent_here(const char *name) {
    json_object *profile = agent_profile(name), *evidence = profile ? agent_probe(profile) : NULL;
    bool found = f_string(evidence, "executable_path") != NULL;
    json_object_put(evidence); json_object_put(profile);
    return found;
}
static json_object *missing_tools(json_object *tools) {
    json_object *missing = json_object_new_array();
    for (size_t i = 0; i < away_length(tools) && i < AWAY_COMMITS; i++) {
        const char *tool = f_text(json_object_array_get_idx(tools, i));
        if (tool && !(strncmp(tool, "profile:", 8) ? on_path(tool) : agent_here(tool + 8))) json_object_array_add(missing, json_object_new_string(tool));
    }
    return missing;
}
static json_object *agents_here(void) {
    json_object *names = json_object_new_array();
    const char *name;
    for (size_t i = 0; (name = agent_builtin_name(i)); i++) if (agent_here(name)) json_object_array_add(names, json_object_new_string(name));
    return names;
}

/* Plans from elsewhere that this host still works on. */
static int64_t active_plans(void) {
    char root[F_PATH], directory[F_PATH];
    int64_t count = 0;
    struct dirent *entry;
    DIR *all = f_path(root, sizeof(root), f_home, "fleet/away") ? NULL : opendir(root);
    while (all && (entry = readdir(all))) {
        char *run, *state;
        if (strncmp(entry->d_name, "away_", 5) || f_path(directory, sizeof(directory), root, entry->d_name) || !(run = f_read_line(directory, "run-dir", F_PATH))) continue;
        state = f_read_line(run, "state", 64);
        count += state && strcmp(state, "succeeded") && strcmp(state, "failed") && strcmp(state, "cancelled") && strcmp(state, "recovery-required");
        free(run); free(state);
    }
    if (all) closedir(all);
    return count;
}
/* How much this host does already, and how much its admission policy lets it. */
static json_object *load(void) {
    char *argv[] = {(char *)f_hydra, "admission", "status", "--json", NULL};
    json_object *status = f_run_hydra(argv, 10), *data = f_field(status, "data"), *out = json_object_new_object();
    int64_t limit = json_object_get_int64(f_field(data, "host_limit"));
    int64_t busy = json_object_get_int64(f_field(data, "reserved")) + json_object_get_int64(f_field(data, "queued")), plans = active_plans();
    f_int_add(out, "capacity", limit > 0 ? limit : 1); f_int_add(out, "busy", busy > plans ? busy : plans);
    f_int_add(out, "disk_free_kb", json_object_get_int64(f_field(data, "disk_free_kb"))); f_int_add(out, "disk_floor_kb", json_object_get_int64(f_field(data, "disk_floor_kb")));
    f_int_add(out, "processors", (int64_t)sysconf(_SC_NPROCESSORS_ONLN));
    json_object_put(status);
    return out;
}
static json_object *facts(json_object *args) {
    json_object *out = json_object_new_object(), *roots = f_field(args, "roots"), *tools = f_field(args, "tools"), *handshake = f_handshake();
    char project[F_PATH] = "";
    if (away_length(roots) <= AWAY_COMMITS) (void)project_of(roots, project);
    f_nullable_add(out, "project", project[0] ? project : NULL);
    json_object_object_add(out, "platform", json_object_get(f_field(f_field(handshake, "data"), "platform")));
    if (tools) json_object_object_add(out, "missing", missing_tools(tools));
    else json_object_object_add(out, "agents", agents_here());
    json_object_object_add(out, "load", load());
    json_object_put(handshake);
    return f_success(AWAY_NAME, out);
}

/* The registered project a request names, which this process then works in. */
static bool enter_project(json_object *args) {
    const char *project = f_string(args, "project");
    json_object *handshake, *projects;
    bool known = false;
    if (!project || *project != '/') return false;
    handshake = f_handshake(); projects = f_field(f_field(handshake, "data"), "projects");
    for (size_t i = 0; !known && i < away_length(projects); i++) {
        const char *path = f_string(json_object_array_get_idx(projects, i), "path");
        known = path && !strcmp(path, project);
    }
    json_object_put(handshake);
    return known && !chdir(project);
}
/* Which of the commits the project has already. */
static json_object *have(json_object *args) {
    json_object *commits = f_field(args, "commits"), *found = json_object_new_array(), *out = json_object_new_object();
    for (size_t i = 0; i < away_length(commits) && i < AWAY_COMMITS; i++) {
        const char *commit = f_text(json_object_array_get_idx(commits, i));
        if (has_commit(".", commit)) json_object_array_add(found, json_object_new_string(commit));
    }
    json_object_object_add(out, "have", found);
    return f_success(AWAY_NAME, out);
}

static bool away_directory(json_object *args, bool create, char directory[F_PATH]) {
    const char *id = f_string(args, "id");
    char root[F_PATH];
    struct stat info;
    if (!id || strncmp(id, "away_", 5) || !task_hex(id + 5, 32) || f_path(root, sizeof(root), f_home, "fleet/away") || f_path(directory, F_PATH, root, id)) return false;
    if (create && (f_mkdirs(root) || (mkdir(directory, 0700) && errno != EEXIST))) return false;
    return !lstat(directory, &info) && S_ISDIR(info.st_mode) && info.st_uid == getuid();
}
/* One piece of the commits the host lacks. A piece sent twice is written
 * twice, so a lost answer does no harm. */
static json_object *put(json_object *args, const char *directory) {
    const char *hex = f_string(args, "hex");
    int64_t offset = json_object_get_int64(f_field(args, "offset"));
    size_t size = hex ? strlen(hex) / 2 : 0;
    char path[F_PATH], *bytes = malloc(size + 1);
    int fd = -1;
    bool written = false;
    if (bytes && hex && size && size <= AWAY_CHUNK && offset >= 0 && strspn(hex, "0123456789abcdef") == size * 2 && !f_hex_decode(hex, size, bytes) &&
        !f_path(path, sizeof(path), directory, "source.bundle") && (fd = open(path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)) >= 0)
        written = lseek(fd, (off_t)offset, SEEK_SET) == (off_t)offset && !f_write_all(fd, bytes, size) && !ftruncate(fd, (off_t)(offset + (int64_t)size));
    if (fd >= 0 && close(fd)) written = false;
    free(bytes);
    return written ? f_success(AWAY_NAME, json_object_new_object()) : refuse("io_failed", "the host could not store the commits");
}
/* One piece of the commits that come back. */
static json_object *get(json_object *args, const char *directory) {
    int64_t offset = json_object_get_int64(f_field(args, "offset"));
    char path[F_PATH], digest[65], *bytes = malloc(AWAY_CHUNK + 1), *hex = malloc(AWAY_CHUNK * 2 + 1);
    json_object *out = NULL;
    struct stat info;
    ssize_t size = -1;
    int fd = -1;
    if (bytes && hex && offset >= 0 && !f_path(path, sizeof(path), directory, "result.bundle") && !f_hash(path, digest) && (fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC)) >= 0 && !fstat(fd, &info))
        size = pread(fd, bytes, AWAY_CHUNK, (off_t)offset);
    if (size >= 0) {
        for (ssize_t i = 0; i < size; i++) { hex[2 * i] = "0123456789abcdef"[(unsigned char)bytes[i] >> 4]; hex[2 * i + 1] = "0123456789abcdef"[(unsigned char)bytes[i] & 15]; }
        hex[2 * size] = '\0';
        out = json_object_new_object();
        f_string_add(out, "hex", hex); f_string_add(out, "sha256", digest); f_int_add(out, "size", (int64_t)info.st_size);
    }
    if (fd >= 0) close(fd);
    free(bytes); free(hex);
    return out ? f_success(AWAY_NAME, out) : refuse("io_failed", "the host could not read the result");
}

/* What the shell printed, "key<TAB>value" a line, as an object. */
static json_object *pairs(char *text) {
    json_object *out = json_object_new_object();
    for (char *line = text, *next; line && *line; line = next) {
        char *value;
        if ((next = strchr(line, '\n'))) *next++ = '\0';
        if (!(value = strchr(line, '\t'))) continue;
        *value++ = '\0';
        f_string_add(out, line, value);
    }
    return out;
}
static json_object *shell(const char *op, const char *directory, const char *word, const char *step) {
    char *argv[] = {(char *)f_hydra, "fleet-away", (char *)op, (char *)directory, (char *)word, (char *)step, NULL};
    struct f_capture cap = {0};
    json_object *result;
    unsetenv("HYDRA_WORKTREE"); setenv("HYDRA_NONINTERACTIVE", "1", 1); setenv("HYDRA_NO_SWITCH", "1", 1);
    if (f_run(argv, NULL, 0, 280, &cap)) result = refuse("exec_failed", "the host could not run Hydra");
    else if (cap.status) {
        const char *error = strstr(cap.err, "Error: ");
        char text[1024];
        size_t length = strcspn(error ? error + 7 : cap.err, "\n");
        (void)f_format(text, sizeof(text), "%.*s", (int)(length < 1000 ? length : 1000), error ? error + 7 : cap.err);
        result = refuse(cap.timeout ? "timeout" : "refused", text[0] ? text : "the host refused, without saying why");
    } else result = f_success(AWAY_NAME, pairs(cap.out));
    f_capture_free(&cap);
    return result;
}
static json_object *start(json_object *args, const char *directory) {
    const char *commit = f_string(args, "commit"), *digest = f_string(args, "bundle_sha256");
    char path[F_PATH], actual[65];
    if (!task_hex(commit, 40) && !task_hex(commit, 64)) return refuse("invalid_input", "the plan names no commit");
    /* Sent again after a lost answer, the plan runs already and its commits
     * were unpacked. */
    if (digest && !has_commit(".", commit) && (f_path(path, sizeof(path), directory, "source.bundle") || f_hash(path, actual) || strcmp(actual, digest))) return refuse("damaged", "the commits did not arrive whole");
    if (task_write_json(directory, "compiled.json", f_field(args, "compiled"), true)) return refuse("io_failed", "the host could not store the plan");
    return shell("start", directory, commit, NULL);
}

static json_object *decide(json_object *args, const char *directory) {
    const char *decision = f_string(args, "decision"), *step = f_string(args, "step");
    if (!decision || (strcmp(decision, "approve") && strcmp(decision, "reject")) || !plan_id(step)) return refuse("invalid_input", "the answer is approve or reject, to one step");
    return shell("decide", directory, decision, step);
}

json_object *away_serve(json_object *request) {
    json_object *args = f_field(request, "args");
    const char *op = f_string(args, "op");
    char directory[F_PATH];
    if (!op) return refuse("invalid_input", "the request names no operation");
    if (!strcmp(op, "facts")) return facts(args);
    if (!enter_project(args)) return refuse("unmapped_project", "this host has no such project; set it up again with hydra remote project");
    if (!strcmp(op, "have")) return have(args);
    if (!away_directory(args, !strcmp(op, "put") || !strcmp(op, "start"), directory)) return refuse("not_found", "this host knows no such plan");
    if (!strcmp(op, "put")) return put(args, directory);
    if (!strcmp(op, "get")) return get(args, directory);
    if (!strcmp(op, "start")) return start(args, directory);
    if (!strcmp(op, "decide")) return decide(args, directory);
    if (!strcmp(op, "status") || !strcmp(op, "result") || !strcmp(op, "cancel") || !strcmp(op, "done")) return shell(op, directory, NULL, NULL);
    return refuse("invalid_input", "unknown operation");
}
