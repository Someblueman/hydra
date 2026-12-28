#include "fleet/waiting/waiting.h"
#include "fleet/events/events.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

bool instance_of(struct instance *instance, const char *project, const char *head, const char *id) {
    *instance = (struct instance){0};
    return f_valid_id(project, "project_") && f_valid_id(head, "head_") && f_valid_id(id, "instance_") &&
        !f_copy(instance->head.project, sizeof(instance->head.project), project) && !f_copy(instance->head.id, sizeof(instance->head.id), head) && !f_copy(instance->id, sizeof(instance->id), id) &&
        !f_format(instance->head.directory, sizeof(instance->head.directory), "%s/projects/%s/heads/%s", f_state_root(), project, head) &&
        !f_format(instance->directory, sizeof(instance->directory), "%s/instances/%s", instance->head.directory, id);
}
bool instance_current(const struct instance *instance) {
    return f_record_is(instance->head.directory, "current-instance", instance->id) && f_present(instance->directory) == F_FOUND && !f_record_has(instance->directory, "agent-exit");
}
static bool lock_name(const struct instance *instance, char name[96]) { return !f_format(name, 96, "waiting_%s", instance->id); }
bool instance_lock(const struct instance *instance, const char *operation) {
    char name[96];
    return lock_name(instance, name) && f_lock_within(name, operation, 40);
}
void instance_unlock(const struct instance *instance) {
    char name[96];
    if (lock_name(instance, name)) f_unlock(name);
}

/* --- the lines --- */

/* Field number (from 0) of a line of three or more; its length. */
static size_t field(const char *line, size_t number, const char **start) {
    while (number--) { line += strcspn(line, "\t\n"); if (*line == '\t') line++; }
    *start = line;
    return strcspn(line, "\t\n");
}
static bool field_is(const char *line, size_t number, const char *value) {
    const char *start; size_t length = field(line, number, &start);
    return length == strlen(value) && !strncmp(start, value, length);
}
static bool is_over(const char *line, const struct over *over) {
    const char *key; size_t length = field(line, 2, &key);
    if (over->all || (over->key && field_is(line, 2, over->key)) || (over->turn && field_is(line, 1, "turn")) || (over->notice && field_is(line, 2, "notice"))) return true;
    return over->prefix && length >= strlen(over->prefix) && !strncmp(key, over->prefix, strlen(over->prefix));
}
static char *lines_of(const struct instance *instance) {
    char path[F_PATH];
    return f_path(path, sizeof(path), instance->directory, "waiting") ? NULL : f_read(path, F_LIMIT);
}
/* No two waits of an instance begin at the same time, since that time is part of
 * a wait's ID. A clock that was set back starts afresh. */
static int64_t begins(const struct instance *instance) {
    int64_t now = (int64_t)time(NULL), last = f_record_number(instance->directory, "last-wait");
    return last >= now && last - now < 60 ? last + 1 : now;
}
static void add_wait(struct hydra_text *text, const struct instance *instance, struct waiting *wait) {
    wait->since = begins(instance);
    hydra_text_format(text, "%" PRId64 "\t%s\t%s\t%s\n", wait->since, wait->kind, wait->key, wait->detail);
}
static bool save(const struct instance *instance, const char *whole) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), instance->directory, "waiting")) return false;
    return *whole ? !f_write(path, whole, strlen(whole), true) : !unlink(path) || f_present(path) == F_MISSING;
}
bool record_change(const struct instance *instance, const struct over *over, struct waiting *wait) {
    struct hydra_text text = {0}; char *known = lines_of(instance), *whole; bool done;
    for (const char *line = known; line && *line; line += strcspn(line, "\n") + (line[strcspn(line, "\n")] == '\n'))
        if (!is_over(line, over)) hydra_text_format(&text, "%.*s\n", (int)strcspn(line, "\n"), line);
    free(known);
    if (wait) add_wait(&text, instance, wait);
    if (!(whole = hydra_text_take(&text))) return false;
    done = save(instance, whole) && (!wait || f_record_put_number(instance->directory, "last-wait", wait->since));
    free(whole);
    return done;
}
bool record_open(const struct instance *instance, const char *since, const char *key) {
    char *known = lines_of(instance); bool open = false;
    for (const char *line = known; line && *line && !open; line += strcspn(line, "\n") + (line[strcspn(line, "\n")] == '\n'))
        open = field_is(line, 0, since) && field_is(line, 2, key);
    free(known);
    return open;
}
void record_drop(const struct instance *instance, const char *since, const char *key) {
    if (!instance_lock(instance, "record agent answer")) return;
    /* Another wait can have the same key: the same call, asked again. */
    if (record_open(instance, since, key) && !record_change(instance, &(struct over){.key = key}, NULL)) fputs("Error: the answered request still counts as open\n", stderr);
    instance_unlock(instance);
}
void instance_event(const struct instance *instance, const char *type, const char *agent, const char *payload) {
    struct event_stream stream; char *tree = f_head_field(&instance->head, "worktree");
    /* Notification settings belong to the repository; the agent may have changed
     * to a directory outside it. */
    if (tree && *tree && chdir(tree)) fputs("Warning: the head's worktree cannot be entered\n", stderr);
    free(tree);
    if (!event_stream_of(&stream, instance->head.project, instance->head.id) ||
        !event_record(&stream, &(struct event_new){instance->id, type, "adapter", agent, payload, ""}, NULL)) fputs("Warning: the event of the agent was not recorded\n", stderr);
}
