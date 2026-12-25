/* placement_submit with its two network calls replaced, to end the submitter
 * between a dispatch and its reply. */
#include <sys/wait.h>
#define placement_observe crash_observe
#define task_remote_submit crash_send
#define placement_submit crash_submit
static json_object *crash_observe(const char *alias, const char *required_labels, unsigned seconds, int64_t now, bool drained);
static json_object *crash_send(const char *host, json_object *package, const char *key, const char *trust, int generation, unsigned seconds);
json_object *crash_submit(json_object *package, const char *key, const char *trust, const char *mode, json_object *separate_from, unsigned seconds);
#include "../../src/fleet/placement/placement_submit.c"
#undef placement_observe
#undef task_remote_submit
#undef placement_submit

static enum { SEND_DIE, SEND_ACCEPT, SEND_REFUSE_ALPHA } crash_mode;
static int crash_alpha_reserved;
static char crash_sent[64];

static json_object *crash_observe(const char *alias, const char *required_labels, unsigned seconds, int64_t now, bool drained) {
    json_object *out = observation(alias, admission(4, !strcmp(alias, "alpha") ? crash_alpha_reserved : 1, 0, 0, 8, "gpu", now), NULL, drained);
    (void)required_labels; (void)seconds;
    json_object_object_add(out, "observed_at", json_object_new_int64(now));
    return out;
}
static json_object *crash_send(const char *host, json_object *package, const char *key, const char *trust, int generation, unsigned seconds) {
    (void)package; (void)key; (void)trust; (void)generation; (void)seconds;
    if (crash_mode == SEND_DIE) _exit(0);
    strcat(crash_sent, host); strcat(crash_sent, " ");
    if (crash_mode == SEND_REFUSE_ALPHA && !strcmp(host, "alpha")) return f_error("fleet-task", "unmapped_project", "refused");
    return f_parse("{\"ok\":true,\"data\":{\"runtime\":{\"state\":\"queued\"}}}");
}
static json_object *crash_package(void) {
    json_object *package = json_object_new_object(), *spec = f_parse(spec_text);
    json_object_object_add(spec, "capabilities", f_parse_value("[\"exec\",\"label.gpu\"]"));
    json_object_object_add(package, "spec", spec);
    f_string_add(package, "spec_sha256", "0000000000000000000000000000000000000000000000000000000000000000");
    return package;
}
static void crash_assigned(const char *key, const char *host, const char *reservation) {
    char id[70]; json_object *record;
    assert(!placement_task_id(key, id) && (record = placement_record_read(id)));
    assert(host ? f_string(record, "assigned_host") && !strcmp(f_string(record, "assigned_host"), host) : !f_string(record, "assigned_host"));
    assert(!strcmp(f_string(record, "reservation"), reservation));
    json_object_put(record);
}
static void crash_during_dispatch(void) {
    static const char alias[] = "{\"schema_version\":1,\"target\":\"t\",\"hydra\":\"hydra\",\"home\":\"\",\"multiplex\":false}";
    char directory[F_PATH], path[F_PATH]; json_object *package = crash_package(), *response; pid_t child; int status;
    assert(!f_path(directory, sizeof(directory), f_home, "fleet/remotes") && !f_mkdirs(directory));
    assert(!f_path(path, sizeof(path), directory, "alpha.json") && !f_write(path, alias, strlen(alias), false));
    assert(!f_path(path, sizeof(path), directory, "bravo.json") && !f_write(path, alias, strlen(alias), false));
    crash_mode = SEND_DIE; assert((child = fork()) >= 0);
    if (!child) { json_object_put(crash_submit(package, "crash", NULL, "auto", NULL, 5)); _exit(1); }
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    crash_assigned("crash", "alpha", "unknown");
    /* alpha may hold the task now and looks busier; the key still goes there. */
    crash_mode = SEND_ACCEPT; crash_alpha_reserved = 3;
    response = crash_submit(package, "crash", NULL, "auto", NULL, 5);
    assert(json_object_get_boolean(f_field(response, "ok")) && !strcmp(crash_sent, "alpha ")); json_object_put(response);
    crash_assigned("crash", "alpha", "accepted");
    /* A definitive refusal holds nothing: the next host is tried and assigned. */
    crash_mode = SEND_REFUSE_ALPHA; crash_alpha_reserved = 0; crash_sent[0] = '\0';
    response = crash_submit(package, "refused", NULL, "auto", NULL, 5);
    assert(json_object_get_boolean(f_field(response, "ok")) && !strcmp(crash_sent, "alpha bravo ")); json_object_put(response);
    crash_assigned("refused", "bravo", "accepted");
    json_object_put(package);
}
