#include "fleet/transport/waiting.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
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
static json_object *first_wait(char *record, bool declared) {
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
        if (!turn) break;
    }
    return wait;
}
json_object *f_head_waiting(json_object *head) {
    const char *project = f_string(head, "project_id"), *id = f_string(head, "head_id"), *instance = f_string(head, "current_instance"), *desired = f_string(head, "desired_state");
    char directory[F_PATH], instances[F_PATH], path[F_PATH], *record; json_object *wait;
    if (!desired || strcmp(desired, "running") || !project || !f_name(project) || !id || !f_name(id) || !instance || !f_name(instance) ||
        f_format(directory, sizeof(directory), "%s/projects/%s/heads/%s", f_state_root(), project, id) ||
        f_format(instances, sizeof(instances), "%s/instances/%s", directory, instance) || f_path(path, sizeof(path), instances, "waiting")) return NULL;
    record = f_read(path, RECORD_LIMIT);
    if (!record || !record[0] || instance_has(instances, "agent-exit", false)) { free(record); return NULL; }
    wait = first_wait(record, instance_has(instances, "declared-outcome", true));
    free(record);
    /* Only a head that waits is worth asking tmux about. */
    if (wait && !session_live(directory)) { json_object_put(wait); wait = NULL; }
    return wait;
}
