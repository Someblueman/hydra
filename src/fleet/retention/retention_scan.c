#define _XOPEN_SOURCE 700
#include "fleet/retention/retention.h"
#include "fleet/support/files.h"
#include "fleet/task/task.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static bool terminal(const char *state) {
    return state && (!strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled") || !strcmp(state, "expired"));
}
static int owner_lock(struct rt_record *record) {
    char path[F_PATH]; struct stat st; int fd;
    if (f_path(path, sizeof(path), record->path, record->task ? "owner.lock" : "coordinator.lock")) return -1;
    fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0022)) { close(fd); return -1; }
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    if (record->task ? flock(fd, LOCK_EX | LOCK_NB) : fcntl(fd, F_SETLK, &lock)) { close(fd); return -1; }
    return fd;
}
static const char *inspect_task(struct rt_record *record, json_object **state_out, json_object **accepted_out) {
    json_object *state = task_read_record(record->path, "state.json");
    json_object *accepted = task_read_record(record->path, "acceptance.json");
    const char *current = f_string(state, "state");
    if (!task_runtime_valid(state) || !f_number_is(accepted, "schema_version", 1) ||
        !f_string(accepted, "task_id") || strcmp(f_string(accepted, "task_id"), record->id) ||
        !f_string(accepted, "project") || !f_string(accepted, "project_id") ||
        !json_object_is_type(f_field(accepted, "accepted_at"), json_type_int) ||
        !task_hex(f_string(accepted, "spec_sha256"), 64)) current = NULL;
    if (f_string(accepted, "project_id") && f_copy(record->project, sizeof(record->project), f_string(accepted, "project_id"))) current = NULL;
    const char *key = f_string(accepted, "submission_key");
    if (!key || !f_name(key) || strlen(key) > 128 || snprintf(record->submission_key, sizeof(record->submission_key), "key:%s", key) >= (int)sizeof(record->submission_key)) current = NULL;
    const char *result_state = f_string(state, "result_state");
    if (result_state && (!strcmp(result_state, "sealing") || !strcmp(result_state, "unknown"))) current = NULL;
    const char *cancellation = f_string(state, "cancellation");
    if (cancellation && !strcmp(cancellation, "unknown")) current = NULL;
    *state_out = state; *accepted_out = accepted; return current;
}
static const char *inspect_run(struct rt_record *record, char **run_state_out, char **run_id_out, char **project_out) {
    char *run_state = f_read_line(record->path, "state", 128); char *run_id = f_read_line(record->path, "run-id", 128);
    char *project = f_read_line(record->path, "project-id", 128); struct stat st; char path[F_PATH];
    const char *current = run_state;
    if (!run_id || strcmp(run_id, record->id) || !project || strcmp(project, record->project)) current = NULL;
    if (f_path(path, sizeof(path), record->path, ".drive.lock") || !lstat(path, &st)) current = NULL;
    if (f_path(path, sizeof(path), record->path, "residual-children.tsv") || (!lstat(path, &st) && st.st_size)) current = NULL;
    *run_state_out = run_state; *run_id_out = run_id; *project_out = project; return current;
}
static int inspect_record(struct rt_record *record) {
    struct stat st; char path[F_PATH]; json_object *state = NULL, *accepted = NULL, *expiry = NULL;
    const char *current; char *run_state = NULL, *run_id = NULL, *project = NULL;
    if (lstat(record->path, &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0022)) return -1;
    record->owner = owner_lock(record);
    if (record->owner < 0) { record->protected = true; record->reason = "owner_locked_or_unavailable"; }
    current = record->task ? inspect_task(record, &state, &accepted) : inspect_run(record, &run_state, &run_id, &project);
    if (!terminal(current)) { record->protected = true; record->reason = "active_or_unresolved"; }
    if (f_path(path, sizeof(path), record->path, "retention-pin.json")) goto bad;
    if (!lstat(path, &st)) { record->protected = true; record->reason = "pinned"; }
    else if (errno != ENOENT) goto bad;
    expiry = retention_state(record->path);
    record->expired = expiry != NULL;
    json_object_put(expiry); json_object_put(accepted); json_object_put(state);
    free(run_state); free(run_id); free(project); return 0;
bad:
    json_object_put(accepted); json_object_put(state); free(run_state); free(run_id); free(project); return -1;
}
static struct rt_record *record_new(struct rt_inventory *inventory) {
    if (inventory->count == inventory->room) {
        size_t room = inventory->room ? inventory->room * 2 : 64;
        struct rt_record *grown = realloc(inventory->records, room * sizeof(*grown));
        if (!grown) return NULL;
        memset(grown + inventory->room, 0, (room - inventory->room) * sizeof(*grown));
        inventory->records = grown; inventory->room = room;
    }
    return &inventory->records[inventory->count++];
}
/* Reads the record named by path, id, project and task, holding its owner lock
 * in record->owner when it is free. counts bounds the files looked at. */
static int record_read(struct rt_inventory *counts, struct rt_record *record) {
    record->owner = -1;
    record->files = json_object_new_array(); record->refs = json_object_new_object();
    if (inspect_record(record) || rt_record_files(counts, record)) return -1;
    int64_t audit_until = retention_audit_until(record->path);
    if (!record->expired && audit_until > counts->now) {
        record->protected = true; record->reason = "declared_audit_window";
    } else if (!record->expired && (record->newest <= 0 || record->newest > counts->now || counts->now - record->newest < counts->audit_seconds)) {
        record->protected = true; record->reason = "audit_window";
    }
    return 0;
}
void rt_unlock(struct rt_record *record) {
    if (record->owner >= 0) close(record->owner);
    record->owner = -1;
    json_object_put(record->files); record->files = NULL;
}
/* The lock is not kept: an inventory of thousands would need as many open
 * files. rt_apply takes it again and reads the record anew before it expires
 * anything. */
static int record_add(struct rt_inventory *inventory, const char *root, const char *project,
                      bool tasks, const char *id) {
    struct rt_record *record = record_new(inventory); int status;
    if (!record) return -1;
    record->owner = -1; record->task = tasks;
    if (f_copy(record->id, sizeof(record->id), id) || f_copy(record->project, sizeof(record->project), project) ||
        f_path(record->path, sizeof(record->path), root, id)) return -1;
    status = record_read(inventory, record); rt_unlock(record); return status;
}
int rt_reread(const struct rt_inventory *inventory, struct rt_record *record, json_object **scanned) {
    struct rt_inventory counts = {.now = inventory->now, .audit_seconds = inventory->audit_seconds};
    struct rt_record now = {.task = record->task}; int status;
    memcpy(now.path, record->path, sizeof(now.path)); memcpy(now.id, record->id, sizeof(now.id));
    memcpy(now.project, record->project, sizeof(now.project));
    status = record_read(&counts, &now);
    *scanned = record->refs;
    record->owner = now.owner; record->files = now.files; record->refs = now.refs;
    record->payload_bytes = now.payload_bytes; record->newest = now.newest;
    if (now.protected) { record->protected = true; record->reason = now.reason; }
    return status;
}
static DIR *private_directory(const char *root) {
    int fd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW); DIR *dir;
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0022)) { close(fd); errno = EACCES; return NULL; }
    dir = fdopendir(fd); if (!dir) close(fd);
    return dir;
}
static bool record_name(const char *name, bool task) {
    return f_name(name) && (!task || task_hex(name + 5, 64));
}
static int record_list(struct rt_inventory *inventory, const char *root, const char *project, bool tasks) {
    DIR *dir = private_directory(root); struct dirent *entry; int result = -1;
    if (!dir) return errno == ENOENT ? 0 : -1;
    while ((entry = readdir(dir))) {
        if (strncmp(entry->d_name, tasks ? "task_" : "run_", tasks ? 5 : 4)) continue;
        if (!record_name(entry->d_name, tasks) || inventory->count == RT_RECORDS) goto done;
        if (record_add(inventory, root, project, tasks, entry->d_name)) goto done;
    }
    result = 0;
done:
    closedir(dir); return result;
}
static int project_directory(const char *home, bool moved) {
    /* Validate every ancestor, including an empty projects directory. A state
     * root outside the home starts at that root. */
    const char *const parts[] = {"state", "v2", "projects", NULL}; struct stat st;
    int fd = open(home, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (moved && fd >= 0 && (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0022))) { close(fd); errno = EACCES; return -1; }
    for (size_t i = moved ? 2 : 0; fd >= 0 && parts[i]; i++) {
        int child = task_owned_directory(fd, parts[i], false); close(fd); fd = child;
    }
    return fd;
}
static int scan_project(struct rt_inventory *inventory, int parent, const char *projects, const char *name) {
    char path[F_PATH]; int project, workflows, runs;
    if (!f_name(name)) return -1;
    project = task_owned_directory(parent, name, false); if (project < 0) return -1;
    workflows = task_owned_directory(project, "workflows", false); close(project);
    if (workflows < 0) return errno == ENOENT ? 0 : -1;
    runs = task_owned_directory(workflows, "runs", false); close(workflows);
    if (runs < 0) return errno == ENOENT ? 0 : -1;
    close(runs);
    if (snprintf(path, sizeof(path), "%s/%s/workflows/runs", projects, name) >= (int)sizeof(path)) return -1;
    return record_list(inventory, path, name, false);
}
static int scan_projects(struct rt_inventory *inventory, const char *home, bool moved, const char *projects) {
    struct dirent *entry; int fd = project_directory(home, moved);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    DIR *dir = fdopendir(fd); if (!dir) { close(fd); return -1; }
    while ((entry = readdir(dir))) {
        if (strncmp(entry->d_name, "project_", 8)) continue;
        if (scan_project(inventory, dirfd(dir), projects, entry->d_name)) goto done;
    }
    closedir(dir); return 0;
done:
    closedir(dir); return -1;
}
int rt_scan(struct rt_inventory *inventory) {
    char home[F_PATH], tasks[F_PATH], projects[F_PATH]; const char *root = getenv("HYDRA_STATE_V2_ROOT");
    bool moved = root && *root;
    if (task_store_root(tasks) || record_list(inventory, tasks, "", true)) return -1;
    if (!realpath(moved ? root : f_home, home)) { if (!moved || errno != ENOENT) return -1; }
    else if (snprintf(projects, sizeof(projects), "%s%s/projects", home, moved ? "" : "/state/v2") >= (int)sizeof(projects) ||
             scan_projects(inventory, home, moved, projects)) return -1;
    return rt_links_init(inventory);
}
void rt_release(struct rt_inventory *inventory) {
    for (size_t i = 0; i < inventory->count; i++) {
        struct rt_record *record = &inventory->records[i];
        rt_unlock(record);
        json_object_put(record->refs);
    }
    free(inventory->records); free(inventory->links);
}
