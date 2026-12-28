#include "fleet/state/verify.h"
#include "fleet/events/events.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* A file of a record. line is its first line without NUL bytes, as a shell
 * variable holds it; "" when there is no such file. */
struct field { char *bytes, *line; size_t length; bool file; };
static char *first_line(const char *bytes, size_t length) {
    char *line = malloc(length + 1), *end = line;
    if (!line) return NULL;
    for (size_t i = 0; i < length && bytes[i] != '\n'; i++) if (bytes[i]) *end++ = bytes[i];
    *end = '\0';
    return line;
}
static bool read_whole(struct field *field, FILE *file, size_t size) {
    size_t room = size + 1U;
    field->bytes = malloc(room);
    while (field->bytes && (field->length += fread(field->bytes + field->length, 1, room - field->length, file)) == room) {
        char *grown = realloc(field->bytes, room *= 2U);
        if (!grown) return false;
        field->bytes = grown;
    }
    return field->bytes && !ferror(file);
}
/* A file that cannot be read is as good as none: every check of it fails. */
static struct field field_of(const char *directory, const char *name) {
    struct field field = {0}; char path[F_PATH]; struct stat info; FILE *file = NULL;
    if (!f_path(path, sizeof(path), directory, name) && !stat(path, &info) && S_ISREG(info.st_mode)) file = fopen(path, "r");
    field.file = file && read_whole(&field, file, (size_t)info.st_size);
    if (file) fclose(file);
    if (!field.file) field.length = 0;
    field.line = first_line(field.bytes, field.length);
    return field;
}
static void field_free(struct field *field) { free(field->bytes); free(field->line); }
/* One line, with or without its end, and no carriage return. */
static bool scalar(const struct field *field) {
    const char *end = field->length ? memchr(field->bytes, '\n', field->length) : NULL;
    return field->file && field->length && !memchr(field->bytes, '\r', field->length) && (!end || end == field->bytes + field->length - 1);
}
/* Whether some line of the file is one of the words, a list that ends with NULL. */
static bool has_line(const struct field *field, const char *const words[]) {
    const char *at = field->bytes, *stop = at + field->length;
    while (at && at < stop) {
        const char *end = memchr(at, '\n', (size_t)(stop - at)); size_t length = (size_t)((end ? end : stop) - at);
        for (size_t i = 0; words[i]; i++) if (strlen(words[i]) == length && !memcmp(words[i], at, length)) return true;
        at = end ? end + 1 : stop;
    }
    return false;
}
/* Whether every named file of the record is a scalar. */
static bool scalars(const char *directory, const char *const names[]) {
    bool valid = true;
    for (size_t i = 0; valid && names[i]; i++) { struct field field = field_of(directory, names[i]); valid = scalar(&field); field_free(&field); }
    return valid;
}
static bool field_in(const char *directory, const char *name, const char *const words[]) {
    struct field field = field_of(directory, name); bool found = has_line(&field, words);
    field_free(&field);
    return found;
}
static bool field_is(const char *directory, const char *name, const char *wanted) {
    struct field field = field_of(directory, name); bool same = field.line && !strcmp(field.line, wanted);
    field_free(&field);
    return same;
}
static bool field_empty(const char *directory, const char *name) { return field_is(directory, name, ""); }

/* The terminal mode of a head or an instance, to free; interactive when it
 * records none. */
static char *mode_of(const char *directory) {
    struct field field = field_of(directory, "terminal-mode"); char *mode = field.file && field.length ? field.line : NULL;
    if (mode) field.line = NULL; else mode = strdup("interactive");
    field_free(&field);
    return mode;
}
/* A headless head or instance has "-" for its session and an interactive one
 * has not. */
static bool mode_valid(const char *directory, const char *mode) {
    static const char *const modes[] = {"interactive", "headless", NULL};
    bool none = field_is(directory, "session", "-");
    if (f_record_file(directory, "terminal-mode") && !field_in(directory, "terminal-mode", modes)) return false;
    return strcmp(mode, "headless") ? strcmp(mode, "interactive") || !none : none;
}
static bool instance_valid(const char *instance, const char *id, const char *head_mode) {
    static const char *const names[] = {"instance-id", "session", "started-at", "observed-status", "observed-source",
        "observed-confidence", "observed-at", "observed-exit-code", "provider-session-id", NULL};
    char *mode = mode_of(instance);
    bool valid = mode && !strcmp(mode, head_mode) && mode_valid(instance, mode) && scalars(instance, names) && field_is(instance, "instance-id", id);
    free(mode);
    return valid;
}
static bool current_instance_valid(const char *head, const char *mode) {
    struct field id = field_of(head, "current-instance"); char instances[F_PATH], instance[F_PATH];
    bool valid = id.line && f_id(id.line) && !strncmp(id.line, "instance_", 9) && !f_path(instances, sizeof(instances), head, "instances") && f_record_directory(instances, id.line) &&
        !f_path(instance, sizeof(instance), instances, id.line) && instance_valid(instance, id.line, mode);
    field_free(&id);
    return valid;
}
static bool head_valid(const char *head, const char *id) {
    static const char *const names[] = {"head-id", "branch", "session", "profile", "group", "created-at", "dependencies", "pr",
        "current-instance", "desired-state", "completion-policy", "worktree", "base-ref", NULL};
    static const char *const states[] = {"running", "headless", "stopping", "stopped", NULL};
    static const char *const policies[] = {"declared-done", "observed-exit-zero", "either", NULL};
    char *mode; bool valid;
    if (!f_id(id) || !scalars(head, names) || !f_record_file(head, "task") || !f_record_file(head, "scopes")) return false;
    if (!field_is(head, "head-id", id) || field_empty(head, "branch") || field_empty(head, "session")) return false;
    if (!field_in(head, "desired-state", states) || !field_in(head, "completion-policy", policies)) return false;
    mode = mode_of(head); valid = mode && mode_valid(head, mode) && current_instance_valid(head, mode);
    free(mode);
    return valid;
}
static bool log_valid(const char *path) {
    struct event_log log; bool valid = event_log_read(&log, path, false);
    event_log_free(&log);
    return valid;
}
/* The event log of the head and the activity log of each of its instances. */
static bool activity_valid(const char *instances, const char *id) {
    char name[F_PATH], path[F_PATH];
    if (f_format(name, sizeof(name), "%s/activity.jsonl", id)) return false;
    return !f_record_file(instances, name) || (!f_path(path, sizeof(path), instances, name) && log_valid(path));
}
static bool logs_valid(const char *head) {
    char path[F_PATH], instances[F_PATH]; struct f_names names; bool valid = !f_path(path, sizeof(path), head, "events/events.jsonl") && log_valid(path);
    if (f_path(instances, sizeof(instances), head, "instances") || !f_names_load(&names, instances, "instance_")) return false;
    for (size_t i = 0; i < names.count; i++) if (!activity_valid(instances, names.names[i])) valid = false;
    f_names_free(&names);
    return valid;
}

static int by_text(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }
/* The branch of each head and the same in order, where equal ones are
 * neighbours. */
struct branches { char **of, **sorted; size_t count; };
static bool shared(const struct branches *branches, const char *branch) {
    char *const *found = bsearch(&branch, branches->sorted, branches->count, sizeof(*branches->sorted), by_text);
    size_t at = found ? (size_t)(found - branches->sorted) : 0;
    return found && ((at && !strcmp(found[-1], branch)) || (at + 1 < branches->count && !strcmp(found[1], branch)));
}
static void branches_free(struct branches *branches) {
    for (size_t i = 0; branches->of && i < branches->count; i++) free(branches->of[i]);
    free(branches->of); free(branches->sorted);
}
static bool branches_load(struct branches *branches, const char *directory, const struct f_names *heads) {
    char head[F_PATH]; size_t room = heads->count ? heads->count : 1U;
    *branches = (struct branches){calloc(room, sizeof(char *)), calloc(room, sizeof(char *)), heads->count};
    if (!branches->of || !branches->sorted) return false;
    for (size_t i = 0; i < heads->count; i++) {
        struct field field;
        if (f_path(head, sizeof(head), directory, heads->names[i])) return false;
        field = field_of(head, "branch"); branches->sorted[i] = branches->of[i] = field.line; field.line = NULL;
        field_free(&field);
        if (!branches->of[i]) return false;
    }
    if (heads->count) qsort(branches->sorted, branches->count, sizeof(*branches->sorted), by_text);
    return true;
}
/* Only the directories among the names, as the shell loops skip the rest. */
static void only_directories(struct f_names *names, const char *directory) {
    size_t kept = 0;
    for (size_t i = 0; i < names->count; i++)
        if (f_record_directory(directory, names->names[i])) names->names[kept++] = names->names[i]; else free(names->names[i]);
    names->count = kept;
}

static bool out_of_memory(void) { fputs("state v2: out of memory\n", stderr); return false; }
static bool heads_valid(const char *project) {
    char directory[F_PATH], head[F_PATH]; struct f_names heads; struct branches branches = {0}; bool valid = true;
    if (f_path(directory, sizeof(directory), project, "heads") || !f_names_load(&heads, directory, "head_")) return out_of_memory();
    only_directories(&heads, directory);
    if (!branches_load(&branches, directory, &heads)) valid = out_of_memory();
    else for (size_t i = 0; i < heads.count; i++) {
        if (f_path(head, sizeof(head), directory, heads.names[i])) { valid = false; continue; }
        if (!head_valid(head, heads.names[i])) { fprintf(stderr, "state v2: invalid head record %s\n", head); valid = false; }
        if (!logs_valid(head)) valid = false;
        if (shared(&branches, branches.of[i])) { fprintf(stderr, "state v2: duplicate branch identity '%s' in %s\n", branches.of[i], project); valid = false; }
    }
    branches_free(&branches); f_names_free(&heads);
    return valid;
}
static bool project_valid(const char *project, const char *id) {
    static const char *const names[] = {"project-id", "repo-root", NULL};
    bool valid = f_id(id) && scalars(project, names) && field_is(project, "project-id", id) && !field_empty(project, "repo-root");
    if (!valid) fprintf(stderr, "state v2: invalid project record %s\n", project);
    return heads_valid(project) && valid;
}
static bool schema_valid(const char *root) {
    struct field version = field_of(root, "schema-version"); bool valid = false;
    if (!f_record_file(root, "schema-version")) fputs("state v2: schema-version is missing\n", stderr);
    else if (!(valid = scalar(&version) && version.line && !strcmp(version.line, "2"))) fputs("state v2: unsupported schema version\n", stderr);
    field_free(&version);
    return valid;
}
bool state_valid(void) {
    const char *root = f_state_root(); char directory[F_PATH], project[F_PATH]; struct f_names projects; bool valid = true;
    if (!schema_valid(root) || f_path(directory, sizeof(directory), root, "projects") || !f_names_load(&projects, directory, "project_")) return false;
    only_directories(&projects, directory);
    for (size_t i = 0; i < projects.count; i++)
        if (f_path(project, sizeof(project), directory, projects.names[i]) || !project_valid(project, projects.names[i])) valid = false;
    f_names_free(&projects);
    return valid;
}
int state_command(int argc, char **argv) {
    const char *action = argc && *argv[0] ? argv[0] : "verify";
    if (!strcmp(action, "verify")) {
        if (!state_valid()) return 1;
        puts("State is valid");
        return 0;
    }
    if (!strcmp(action, "backup")) return state_backup();
    if (strcmp(action, "rollback")) { fputs("Usage: hydra state <verify|backup|rollback>\n", stderr); return 1; }
    if (argc != 2) { fputs("Usage: hydra state rollback <backup-path>\n", stderr); return 1; }
    return state_rollback(argv[1]);
}
