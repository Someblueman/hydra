#define _XOPEN_SOURCE 700
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/task/task.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The explicitly configured home may resolve through a user-owned symlink.
 * Within it, task storage never follows links or uses writable shared directories. */
int task_owned_directory(int parent, const char *name, bool create) {
    struct stat st; int fd;
    if (create && mkdirat(parent, name, 0700) && errno != EEXIST) return -1;
    fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return -1;
    if (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0022)) { close(fd); return -1; }
    if (fsync(parent)) { close(fd); return -1; }
    return fd;
}
int task_fleet_directory(const char *name, const char *child, bool strict, char path[F_PATH]) {
    const char *names[] = {"fleet", name, child}; struct stat st; int fd, status; size_t i;
    if (f_mkdirs(f_home) || !realpath(f_home, path)) return -1;
    fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW); if (fd < 0) return -1;
    status = fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0022) ? -1 : 0;
    for (i = 0; !status && i < 3 && names[i]; i++) {
        size_t length = strlen(path); int next = task_owned_directory(fd, names[i], true);
        if (next < 0 || f_format(path + length, F_PATH - length, "/%s", names[i])) status = -1;
        if (next >= 0) { close(fd); fd = next; }
    }
    if (!status && strict && (fstat(fd, &st) || (st.st_mode & 0077))) status = -1;
    close(fd); return status;
}
int task_store_root(char root[F_PATH]) { return task_fleet_directory("tasks", NULL, false, root); }
int task_sync_dir(const char *path) {
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW), status, saved;
    if (fd < 0) return -1;
    /* EINVAL: no directory sync on this file system, as in f_publish_at. */
    status = fsync(fd) && errno != EINVAL ? -1 : 0; saved = errno; close(fd); errno = saved;
    return status;
}
/* The directory is opened as task_sync_dir opens it, never through a link,
 * and f_write_at stages, publishes and syncs through that descriptor. */
int task_write_file(const char *directory, const char *name, const char *data, size_t size, bool replace) {
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), status;
    if (dir < 0) return -1;
    status = f_write_at(dir, name, data, size, replace);
    close(dir); return status;
}
int task_write_json(const char *directory, const char *name, json_object *value, bool replace) {
    const char *text = json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN);
    return task_write_file(directory, name, text, strlen(text), replace);
}
json_object *task_read_record(const char *directory, const char *name) {
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW), fd = -1;
    struct stat st; char bytes[16385]; size_t used; json_object *result = NULL;
    if (dir < 0) return NULL;
    if (fstat(dir, &st) || st.st_uid != geteuid() || (st.st_mode & 0022)) goto done;
    fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > 16384) goto done;
    if (f_read_fd(fd, bytes, sizeof(bytes) - 1, &used) || memchr(bytes, '\0', used)) goto done;
    result = f_parse(bytes);
done:
    if (fd >= 0) close(fd);
    close(dir); return result;
}
