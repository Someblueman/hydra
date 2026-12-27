#include "fleet/wake/wake.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/support/sha256.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int wake_fail(struct wake_error *error, const char *code, const char *message, const char *next) {
    error->code = code;
    (void)hydra_text_show(error->message, sizeof(error->message), message);
    (void)hydra_text_show(error->next, sizeof(error->next), next ? next : "");
    return -1;
}

/* Also the name of its schedule, after "wake-", and part of branch names. */
bool wake_name_ok(const char *name) {
    size_t i, length = strlen(name);
    if (!length || length > WAKE_NAME || name[0] < 'a' || name[0] > 'z' || name[length - 1] == '-') return false;
    for (i = 0; i < length; i++) {
        bool letter = (name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9');
        if (!letter && (name[i] != '-' || name[i + 1] == '-')) return false;
    }
    return true;
}

static int project_path(const char *common, char project[F_PATH]) {
    char *id = f_read_line(common, "hydra/project-id", 128);
    int result = id && f_name(id) ? f_format(project, F_PATH, "%s/projects/%s", f_state_root(), id) : -1;
    free(id);
    return result;
}
int wake_project(char project[F_PATH], struct wake_error *error) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL}, *root;
    struct f_capture cap = {0};
    int found = f_run(argv, NULL, 0, 10, &cap);
    if (!found && !cap.status && cap.out) cap.out[strcspn(cap.out, "\n")] = '\0';
    found = !found && !cap.status && cap.out ? project_path(cap.out, project) : -1;
    f_capture_free(&cap);
    if (found) return wake_fail(error, "project_not_found", "this directory belongs to no Hydra project", "run hydra init in the repository");
    root = f_read_line(project, "repo-root", F_PATH);
    found = root ? chdir(root) : -1;
    free(root);
    return found ? wake_fail(error, "project_not_found", "the checkout of this project is not available", "run hydra init in the repository") : 0;
}

void wake_digest(const char *id, char *out, size_t length) {
    char digest[65];
    f_sha256_text(id, strlen(id), digest);
    memcpy(out, digest, length);
    out[length] = '\0';
}

static int wake_path(char directory[F_PATH], const char *project, const char *name) {
    return f_format(directory, F_PATH, "%s/wakes/%s", project, name);
}
int wake_open(struct wake *wake, const char *project, const char *name, struct wake_error *error) {
    char path[F_PATH];
    enum f_presence found;
    memset(wake, 0, sizeof(*wake));
    wake->lock = -1;
    if (!wake_name_ok(name)) return wake_fail(error, "invalid_input", "a wake's name has 1 to 48 lowercase letters, digits and single hyphens, and starts with a letter", "run hydra wake list");
    if (!hydra_text_copy(wake->name, sizeof(wake->name), name) || !hydra_text_copy(wake->project, sizeof(wake->project), project) ||
        wake_path(wake->directory, project, name) || f_path(path, sizeof(path), wake->directory, "wake.json"))
        return wake_fail(error, "invalid_path", "the path of the wake is too long", NULL);
    found = f_load_json(path, F_LIMIT, &wake->config);
    if (found == F_MISSING) return wake_fail(error, "not_found", "there is no such wake", "run hydra wake list");
    if (found != F_FOUND || !f_string(wake->config, "source") || !f_string(wake->config, "do") || !f_string(wake->config, "wake"))
        return wake_fail(error, "unreadable", "the record of the wake is damaged", "remove the wake and add it again");
    return 0;
}
void wake_close(struct wake *wake) {
    json_object_put(wake->config);
    if (wake->lock >= 0) close(wake->lock);
    wake->config = NULL; wake->lock = -1;
}

static int save(const char *directory, const char *name, json_object *value, bool replace) {
    const char *text = json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN);
    char path[F_PATH];
    return !text || f_path(path, sizeof(path), directory, name) ? -1 : f_write(path, text, strlen(text), replace);
}
int wake_create(const char *project, const char *name, json_object *config, struct wake_error *error) {
    char directory[F_PATH], events[F_PATH];
    if (wake_path(directory, project, name) || f_path(events, sizeof(events), directory, "events")) return wake_fail(error, "invalid_path", "the path of the wake is too long", NULL);
    if (f_mkdirs(events)) return wake_fail(error, "write_failed", "the wake could not be saved", NULL);
    if (!save(directory, "wake.json", config, false)) return 0;
    if (errno == EEXIST) return wake_fail(error, "already_exists", "there already is a wake of that name", "choose another name, or remove it first");
    return wake_fail(error, "write_failed", "the wake could not be saved", NULL);
}

static int by_text(const void *a, const void *b) {
    json_object *const *x = a, *const *y = b;
    return strcmp(json_object_get_string(*x), json_object_get_string(*y));
}
json_object *wake_names(const char *project) {
    json_object *names = json_object_new_array();
    char path[F_PATH], config[F_PATH];
    struct dirent *entry;
    DIR *all = f_path(path, sizeof(path), project, "wakes") ? NULL : opendir(path);
    if (!all) return names;
    while ((entry = readdir(all)))
        if (wake_name_ok(entry->d_name) && !f_format(config, sizeof(config), "%s/%s/wake.json", path, entry->d_name) && !access(config, F_OK))
            json_object_array_add(names, json_object_new_string(entry->d_name));
    closedir(all);
    json_object_array_sort(names, by_text);
    return names;
}

int wake_lock(struct wake *wake, struct wake_error *error) {
    struct flock whole = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    struct timespec pause = {0, 100000000L};
    char path[F_PATH];
    int tries;
    if (f_path(path, sizeof(path), wake->directory, "lock") || (wake->lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600)) < 0)
        return wake_fail(error, "write_failed", "the wake could not be locked", NULL);
    for (tries = 0; tries < 1200 && !f_stopped; tries++) {
        if (!fcntl(wake->lock, F_SETLK, &whole)) return 0;
        if (errno != EACCES && errno != EAGAIN) break;
        nanosleep(&pause, NULL);
    }
    return wake_fail(error, "busy", "another process is working on this wake", "try again in a moment");
}

static int by_time(const void *a, const void *b) {
    json_object *const *x = a, *const *y = b;
    int64_t left = json_object_get_int64(f_field(*x, "recorded_at")), right = json_object_get_int64(f_field(*y, "recorded_at"));
    if (left == right) { left = json_object_get_int64(f_field(*x, "order")); right = json_object_get_int64(f_field(*y, "order")); }
    return left < right ? -1 : left > right;
}
static bool event_ok(json_object *record) {
    json_object *event = f_field(record, "event");
    return f_string(record, "state") && f_string(event, "id") && f_string(event, "title") && f_string(event, "url") &&
        f_string(event, "text") && f_string(event, "from") && f_string(event, "about");
}
json_object *wake_events(const struct wake *wake, struct wake_error *error) {
    json_object *events = json_object_new_array(), *record;
    char path[F_PATH], file[F_PATH];
    struct dirent *entry;
    bool damaged = false;
    DIR *all = f_path(path, sizeof(path), wake->directory, "events") ? NULL : opendir(path);
    while (all && !damaged && (entry = readdir(all))) {
        if (strlen(entry->d_name) != 69 || entry->d_name[0] == '.') continue;
        record = NULL;
        damaged = f_path(file, sizeof(file), path, entry->d_name) || f_load_json(file, F_LIMIT, &record) != F_FOUND || !event_ok(record);
        if (damaged) json_object_put(record);
        else json_object_array_add(events, record);
    }
    if (all) closedir(all);
    if (all && !damaged) { json_object_array_sort(events, by_time); return events; }
    json_object_put(events);
    (void)wake_fail(error, "unreadable", "an event of the wake cannot be read", "remove the wake and add it again");
    return NULL;
}
static int event_name(const char *id, char name[80]) {
    char digest[65];
    wake_digest(id, digest, 64);
    return f_format(name, 80, "events/%s.json", digest);
}
bool wake_event_known(const struct wake *wake, const char *id) {
    char name[80], path[F_PATH];
    return !event_name(id, name) && !f_path(path, sizeof(path), wake->directory, name) && !access(path, F_OK);
}
int wake_event_save(const struct wake *wake, json_object *record) {
    char name[80];
    return event_name(f_string(f_field(record, "event"), "id"), name) ? -1 : save(wake->directory, name, record, true);
}

int wake_status_save(const struct wake *wake, const char *problem) {
    json_object *status = json_object_new_object();
    int result;
    f_int_add(status, "checked_at", (int64_t)time(NULL));
    f_nullable_add(status, "error", problem);
    result = save(wake->directory, "status.json", status, true);
    json_object_put(status);
    return result;
}
json_object *wake_status(const struct wake *wake) {
    json_object *status = NULL;
    char path[F_PATH];
    if (!f_path(path, sizeof(path), wake->directory, "status.json") && f_load_json(path, F_LIMIT, &status) == F_FOUND) return status;
    status = json_object_new_object();
    f_nullable_int_add(status, "checked_at", -1);
    f_nullable_add(status, "error", NULL);
    return status;
}
