#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "text.h"
#include "store_internal.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* One read of each record file of a project, and its head directories. */
static const char *const head_field_names[F_COUNT] = {"/branch", "/desired-state", "/session", "/profile", "/group",
                                                      "/created-at", "/dependencies", "/pr", "/current-instance",
                                                      "/head-id"};
static const char *const instance_field_names[I_COUNT] = {"/instance-id", "/session", "/declared-outcome",
                                                          "/observed-status", "/observed-confidence"};

/* The first line of the file at path, read the first time it is asked for. */
static bool line_get(struct cached_line *c, const char *path, char *out, size_t size) {
    if (!c->state) {
        char text[STORE_TEXT];
        bool ok = store_first_line(path, text, sizeof(text));
        if (!(c->text = strdup(text))) { copy_text(out, size, text); return ok; }
        c->state = ok ? 1 : 2;
    }
    copy_text(out, size, c->text);
    return c->state == 1;
}

/* What one line of a terminal-mode file says; the first line is also kept. */
static void mode_note_line(struct mode_file *m, const char *line, size_t stop, bool first) {
    size_t used = 0, i;
    if (stop == 11U && !memcmp(line, "interactive", 11U)) m->interactive = true;
    if (stop == 8U && !memcmp(line, "headless", 8U)) m->headless = true;
    if (!first) return;
    for (i = 0; i < stop && i < STORE_PATH; i++)
        if (line[i] && used + 1U < sizeof(m->first)) m->first[used++] = line[i];
    m->first[used] = '\0';
}

static void mode_scan(FILE *file, struct mode_file *m) {
    char *line = NULL;
    size_t capacity = 0, count = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        size_t stop = (size_t)length;
        if (stop > 0 && line[stop - 1] == '\n') stop--;
        mode_note_line(m, line, stop, !count++);
    }
    free(line);
}

/* One read gives what has_bytes, is_file, first_line and lines_equal each
 * asked of a terminal-mode file. */
static void mode_load(const char *path, struct mode_file *m) {
    struct stat info;
    FILE *file;
    int fd = path[0] ? open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
    memset(m, 0, sizeof(*m));
    m->read = true;
    if (fd < 0) {
        if (path[0] && stat(path, &info) == 0) { m->regular = S_ISREG(info.st_mode); m->has_bytes = info.st_size > 0; }
        return;
    }
    if (fstat(fd, &info) != 0) { close(fd); return; }
    m->regular = S_ISREG(info.st_mode);
    m->has_bytes = info.st_size > 0;
    file = m->regular ? fdopen(fd, "rb") : NULL;
    if (!file) {
        close(fd);
        m->first_ok = store_first_line(path, m->first, sizeof(m->first));
        return;
    }
    m->first_ok = true;
    mode_scan(file, m);
    fclose(file);
}

void store_files_clear(struct head_files *f) {
    size_t i;
    for (i = 0; i < F_COUNT; i++) free(f->line[i].text);
    for (i = 0; i < I_COUNT; i++) free(f->instance_line[i].text);
    memset(f, 0, sizeof(*f));
}

bool store_head_line(struct head_files *f, const char *directory, enum head_field field, char *out, size_t size) {
    char path[STORE_PATH];
    store_path_join(path, sizeof(path), directory, head_field_names[field]);
    return line_get(&f->line[field], path, out, size);
}

const struct mode_file *store_mode_at(struct mode_file *m, const char *directory) {
    char path[STORE_PATH];
    if (!m->read) {
        store_path_join(path, sizeof(path), directory, "/terminal-mode");
        mode_load(path, m);
    }
    return m;
}

bool store_instance_line(struct head_files *f, const char *directory, enum instance_field field, char *out, size_t size) {
    char path[STORE_PATH];
    store_path_join(path, sizeof(path), directory, instance_field_names[field]);
    return line_get(&f->instance_line[field], path, out, size);
}

static int by_name(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static bool names_add(struct reader *r, size_t *capacity, const char *name) {
    if (r->count == *capacity) {
        size_t next = *capacity ? *capacity * 2U : 32U;
        char **grown = realloc(r->names, next * sizeof(*grown));
        if (!grown) return false;
        r->names = grown; *capacity = next;
    }
    r->names[r->count] = strdup(name);
    if (!r->names[r->count]) return false;
    r->count++;
    return true;
}

/* The head_* directories, in the order a shell glob lists them. */
static bool reader_names(struct reader *r) {
    DIR *stream = store_is_directory(r->heads_dir) ? opendir(r->heads_dir) : NULL;
    struct dirent *entry;
    size_t capacity = 0;
    bool ok = true;
    if (!stream) return true;
    while (ok && (entry = readdir(stream)) != NULL) {
        char path[STORE_PATH];
        if (strncmp(entry->d_name, "head_", 5)) continue;
        store_path_child(path, sizeof(path), r->heads_dir, entry->d_name);
        if (store_is_directory(path)) ok = names_add(r, &capacity, entry->d_name);
    }
    closedir(stream);
    if (ok && r->count) qsort(r->names, r->count, sizeof(*r->names), by_name);
    return ok;
}

/* The head directories and the branch each records, read once. */
bool store_reader_list(struct reader *r) {
    size_t i;
    if (!reader_names(r)) return false;
    r->branches = calloc(r->count ? r->count : 1U, sizeof(*r->branches));
    r->files = calloc(r->count ? r->count : 1U, sizeof(*r->files));
    if (!r->branches || !r->files) return false;
    for (i = 0; i < r->count; i++) {
        char path[STORE_PATH], branch[STORE_TEXT];
        store_path_child(path, sizeof(path), r->heads_dir, r->names[i]);
        (void)store_head_line(&r->files[i], path, F_BRANCH, branch, sizeof(branch));
        if (!(r->branches[i] = strdup(branch))) return false;
    }
    return true;
}

void store_reader_free(struct reader *r) {
    size_t i;
    for (i = 0; i < r->count; i++) {
        free(r->names[i]);
        if (r->branches) free(r->branches[i]);
        if (r->files) store_files_clear(&r->files[i]);
    }
    free(r->names); free(r->branches); free(r->files);
}

/* The project this repository is, and where its records are. */
void store_reader_locate(struct reader *r) {
    const struct store_location *w = r->where;
    char path[STORE_PATH], id[STORE_TEXT] = "";
    if (w->common[0]) {
        store_path_join(path, sizeof(path), w->common, "/hydra/project-id");
        if (store_is_file(path)) (void)store_first_line(path, id, sizeof(id));
    }
    if (store_valid_id(id)) {
        copy_text(r->project, sizeof(r->project), id);
        store_path(r->project_dir, sizeof(r->project_dir), "%s/projects/%s", w->state_root, id);
    }
    store_path_join(r->heads_dir, sizeof(r->heads_dir), r->project_dir, "/heads");
    store_path(r->queue_dir, sizeof(r->queue_dir), "%s/state/v2/projects/%s/queue", w->home, r->project);
}
