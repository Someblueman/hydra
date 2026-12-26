#include "fleet/transport/waiting.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RECORD_LIMIT 65536U

static bool instance_has(const char *directory, const char *name, bool content) {
    char path[F_PATH], *text; bool has;
    if (f_path(path, sizeof(path), directory, name)) return false;
    if (!content) return !access(path, F_OK);
    text = f_read(path, 4096); has = text && text[0];
    free(text); return has;
}
static bool session_live(const char *head_directory) {
    char *session = f_read_line(head_directory, "session", 256), target[300]; struct f_capture cap = {0};
    char *argv[] = {"tmux", "has-session", "-t", target, NULL}; bool live;
    live = session && session[0] && !f_format(target, sizeof(target), "=%s", session) && !f_run(argv, NULL, 0, 5, &cap) && !cap.status && !cap.timeout;
    f_capture_free(&cap); free(session); return live;
}
/* Splits a line of the record: since, kind, key and detail. */
static bool wait_fields(char *line, char *field[4]) {
    static const char *const kinds[] = {"permission", "question", "turn", NULL}; size_t i;
    for (i = 0, field[0] = line; i < 3 && (field[i + 1] = strchr(field[i], '\t')); i++) *field[i + 1]++ = '\0';
    return i == 3 && field[0][0] != '0' && strlen(field[0]) <= 10 && field[0][0] && !field[0][strspn(field[0], "0123456789")] && f_listed(kinds, field[1]);
}
/* The oldest question or permission, else a finished turn unless an outcome
 * was declared. */
static json_object *first_wait(char *record, bool declared, const char **key) {
    json_object *wait = NULL; char *line, *rest = NULL, *field[4];
    for (line = strtok_r(record, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        bool turn;
        if (!wait_fields(line, field)) continue;
        turn = !strcmp(field[1], "turn");
        if (turn && (declared || wait)) continue;
        json_object_put(wait); wait = json_object_new_object();
        f_string_add(wait, "kind", field[1]);
        json_object_object_add(wait, "since", json_object_new_int64(strtoll(field[0], NULL, 10)));
        json_object_object_add(wait, "detail", strcmp(field[3], "-") && field[3][0] ? json_object_new_string(field[3]) : NULL);
        *key = field[2];
        if (!turn) break;
    }
    return wait;
}
/* How `hydra reply` can answer, as lifecycle_waiting_reply (lib/lifecycle.sh)
 * decides: the hook of a request must still be there to take the answer. */
static const char *reply_mode(const char *instance_directory, json_object *wait, const char *key) {
    const char *kind = f_string(wait, "kind"), *last = strrchr(key, '/'); char path[F_PATH], *listener; long pid;
    if (!strcmp(kind, "turn")) return strcmp(key, "turn") ? "terminal" : "prompt";
    if (f_format(path, sizeof(path), "%s/requests/%lld-%s", instance_directory, (long long)json_object_get_int64(f_field(wait, "since")), last ? last + 1 : key)) return "terminal";
    listener = f_read_line(path, "listener", 32);
    pid = listener && listener[0] >= '1' && listener[0] <= '9' && !listener[strspn(listener, "0123456789")] ? strtol(listener, NULL, 10) : 0;
    free(listener);
    if (pid <= 0 || pid > INT_MAX || kill((pid_t)pid, 0)) return "terminal";
    return !strcmp(kind, "question") ? "answers" : "decision";
}
static void add_reply(json_object *wait, const char *instance_directory, const char *instance, const char *key) {
    char id[512];
    if (f_format(id, sizeof(id), "%s:%lld:%s", instance, (long long)json_object_get_int64(f_field(wait, "since")), key)) return;
    f_string_add(wait, "id", id); f_string_add(wait, "reply", reply_mode(instance_directory, wait, key));
}
json_object *f_head_waiting(json_object *head) {
    const char *project = f_string(head, "project_id"), *id = f_string(head, "head_id"), *instance = f_string(head, "current_instance"), *desired = f_string(head, "desired_state");
    char directory[F_PATH], instances[F_PATH], path[F_PATH], *record; const char *key = ""; json_object *wait;
    if (!desired || strcmp(desired, "running") || !project || !f_name(project) || !id || !f_name(id) || !instance || !f_name(instance) ||
        f_format(directory, sizeof(directory), "%s/projects/%s/heads/%s", f_state_root(), project, id) ||
        f_format(instances, sizeof(instances), "%s/instances/%s", directory, instance) || f_path(path, sizeof(path), instances, "waiting")) return NULL;
    record = f_read(path, RECORD_LIMIT);
    if (!record || !record[0] || instance_has(instances, "agent-exit", false)) { free(record); return NULL; }
    wait = first_wait(record, instance_has(instances, "declared-outcome", true), &key);
    if (wait) add_reply(wait, instances, instance, key);
    free(record);
    /* Only a head that waits is worth asking tmux about. */
    if (wait && !session_live(directory)) { json_object_put(wait); wait = NULL; }
    return wait;
}
