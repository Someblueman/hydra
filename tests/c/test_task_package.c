#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/task/task.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

const char *f_home, *f_hydra;
static json_object *draft(void) {
    return f_parse("{\"schema_version\":1,\"host\":\"build\",\"project\":\"/srv/project\","
        "\"source\":{\"commit\":\"0123456789012345678901234567890123456789\"},"
        "\"work\":{\"kind\":\"exec\",\"argv\":[\"printf\",\"%s\",\"literal ; $(text)\"]},"
        "\"inputs\":[],\"outputs\":[\"result.txt\"],\"capabilities\":[\"exec\"],\"completion\":\"command-exit\","
        "\"limits\":{\"transport_seconds\":30,\"queue_seconds\":60,\"startup_seconds\":60,"
        "\"execution_seconds\":120,\"cancellation_seconds\":10,\"log_bytes\":4096,\"artifact_bytes\":4096}}");
}
static void validation(void) {
    const char *bad[] = {"", "/abs", "a/", "a//b", "a/../b", "../b", ".git/config", ".GIT/config", "a\\b", "a\nb", ".hydra-task/x", NULL};
    json_object *obj = draft(), *copy = task_spec(obj, false), *value; size_t i;
    assert(copy); json_object_put(copy);
    assert(task_path("context/task prompt.txt") && task_path("result.txt"));
    for (i = 0; bad[i]; i++) assert(!task_path(bad[i]));
    f_string_add(obj, "unknown", "field"); assert(!task_spec(obj, false)); json_object_object_del(obj, "unknown");
    f_string_add(obj, "completion", "idle"); assert(!task_spec(obj, false)); f_string_add(obj, "completion", "command-exit");
    value = f_field(obj, "limits"); json_object_object_add(value, "execution_seconds", json_object_new_int64(4294967416LL));
    assert(!task_spec(obj, false)); json_object_object_add(value, "execution_seconds", json_object_new_int(120));
    json_object_object_add(value, "queue_seconds", json_object_new_string("60")); assert(!task_spec(obj, false));
    json_object_object_add(value, "queue_seconds", json_object_new_int(60));
    json_object_array_add(f_field(obj, "outputs"), json_object_new_string("result.txt")); assert(!task_spec(obj, false));
    json_object_put(obj);
    obj = draft(); value = f_field(f_field(obj, "work"), "argv");
    json_object_array_add(value, json_object_new_string_len("a\0b", 3)); assert(!task_spec(obj, false));
    json_object_put(obj);
}
static char *run(char *const argv[]) {
    struct f_capture cap = {0}; char *out;
    assert(!f_run(argv, NULL, 0, 30, &cap) && cap.status == 0);
    out = cap.out; cap.out = NULL; f_capture_free(&cap); return out;
}
/* The specification is read without the bundle beside it: text in its place
 * that is not even JSON does not matter. Any other layout, a cut file or
 * another specification is left to the reader of the whole file. */
/* No specification from a package that is cut, changed or gone. */
static void damaged_packages(const char *path, char *whole, const char *digest) {
    assert(!f_write(path, whole, strlen(whole) - 1, true) && !task_package_spec(path, digest));
    *strstr(whole, "4096") = '5'; assert(!f_write(path, whole, strlen(whole), true) && !task_package_spec(path, digest));
    assert(!f_write(path, whole, 40, true) && !task_package_spec(path, digest)); assert(!f_write(path, whole + 1, strlen(whole) - 1, true) && !task_package_spec(path, digest));
    assert(!unlink(path) && !task_package_spec(path, digest));
}
static void specification_alone(const char *dir) {
    char path[F_PATH], digest[65], other[65]; json_object *input = draft(), *spec, *read; struct hydra_text package = {0}; char *whole; const char *text;
    json_object_array_add(f_field(f_field(input, "work"), "argv"), json_object_new_string("}{\"\\ \xc3\xa9 ],"));
    f_string_add(f_field(input, "source"), "bundle_sha256", "0123456789012345678901234567890123456789012345678901234567890123");
    spec = task_spec(input, true); assert(spec && !task_json_hash(spec, digest) && !f_path(path, sizeof(path), dir, "package.json"));
    text = json_object_to_json_string_ext(spec, JSON_C_TO_STRING_PLAIN);
    hydra_text_format(&package, "{\"schema_version\":1,\"spec\":%s,\"bundle_hex\":not json,\"spec_sha256\":\"%s\"}", text, digest);
    whole = hydra_text_take(&package); assert(whole && !f_write(path, whole, strlen(whole), false));
    read = task_package_spec(path, digest); assert(read && json_object_equal(read, spec)); json_object_put(read);
    memset(other, 'a', 64); other[64] = '\0'; assert(!task_package_spec(path, other) && !task_package_spec(path, NULL) && !task_package_spec(path, ""));
    damaged_packages(path, whole, digest);
    free(whole); json_object_put(spec); json_object_put(input);
}
static void exact_source(const char *dir) {
    char code[F_PATH], bundle[F_PATH], *out, commit[65]; json_object *spec = draft(), *response, *package, *inspected;
    char *init[] = {"git", "-C", (char *)dir, "init", "--template=", NULL};
    char *add[] = {"git", "-C", (char *)dir, "add", "code", NULL};
    char *save[] = {"git", "-C", (char *)dir, "-c", "user.name=Task", "-c", "user.email=task@example.invalid", "-c", "core.hooksPath=/dev/null", "-c", "commit.gpgSign=false", "commit", "-m", "source", NULL};
    char *head[] = {"git", "-C", (char *)dir, "rev-parse", "HEAD", NULL};
    char *fetch[] = {"git", "-C", (char *)dir, "fetch", bundle, "refs/heads/task-source", NULL};
    char *show[] = {"git", "-C", (char *)dir, "show", "FETCH_HEAD:code", NULL};
    free(run(init)); assert(!f_path(code, sizeof(code), dir, "code"));
    assert(!f_write(code, "committed\n", 10, false)); free(run(add)); free(run(save)); out = run(head);
    out[strcspn(out, "\n")] = '\0'; assert(!f_copy(commit, sizeof(commit), out)); free(out);
    f_string_add(f_field(spec, "source"), "commit", commit);
    assert(!f_write(code, "dirty\n", 6, true));
    response = task_prepare(dir, NULL, spec); assert(json_object_get_boolean(f_field(response, "ok"))); package = f_field(response, "data");
    inspected = task_inspect(package); assert(json_object_get_boolean(f_field(inspected, "ok"))); json_object_put(inspected);
    assert(!f_path(bundle, sizeof(bundle), dir, "received.bundle")); assert(!f_hex_write(bundle, f_string(package, "bundle_hex"), 0600));
    free(run(fetch)); out = run(show); assert(!strcmp(out, "committed\n")); free(out);
    out = f_read(code, 100); assert(out && !strcmp(out, "dirty\n")); free(out);
    /* A checksum-valid payload that is not a Git bundle still fails inspection. */
    f_string_add(package, "bundle_hex", "626164");
    assert(!f_write(bundle, "bad", 3, true)); assert(!f_hash(bundle, commit));
    f_string_add(f_field(f_field(package, "spec"), "source"), "bundle_sha256", commit);
    assert(!task_json_hash(f_field(package, "spec"), commit)); f_string_add(package, "spec_sha256", commit);
    inspected = task_inspect(package); assert(!json_object_get_boolean(f_field(inspected, "ok"))); json_object_put(inspected);
    json_object_put(response); json_object_put(spec);
}
static void record(const char *directory, const char *text) {
    json_object *state = f_parse(text);
    assert(state && !task_write_json(directory, "state.json", state, true)); json_object_put(state);
}
#define RUNNING "{\"schema_version\":1,\"state\":\"running\",\"launch_intent\":\"started\",\"run_id\":\"run_1\"}"
#define SEALING "{\"schema_version\":1,\"state\":\"succeeded\",\"launch_intent\":\"started\",\"run_id\":\"run_1\",\"exit_status\":0,\"result_state\":\"sealing\"}"
#define READY "{\"schema_version\":1,\"state\":\"succeeded\",\"launch_intent\":\"started\",\"run_id\":\"run_1\",\"exit_status\":0,\"result_state\":\"ready\"}"
/* The result is ready; nothing read on the way there may call the task lost. */
static bool finished(const char *id) {
    json_object *response = task_status(id), *runtime = f_field(f_field(response, "data"), "runtime");
    const char *state = f_string(runtime, "state"), *sealed = f_string(runtime, "result_state"); bool ready;
    assert(state && strcmp(state, "outcome_unknown")); assert(!sealed || strcmp(sealed, "unknown"));
    ready = sealed && !strcmp(sealed, "ready"); json_object_put(response); return ready;
}
static void owner(const char *directory, const char *lock, int started) {
    int fd = open(lock, O_RDWR | O_CREAT, 0600);
    assert(fd >= 0 && !flock(fd, LOCK_EX)); record(directory, RUNNING);
    assert(write(started, "x", 1) == 1);
    record(directory, SEALING); record(directory, READY); _exit(0);
}
static void end_under_read(const char *id, const char *directory, const char *lock) {
    int started[2], status; char byte; pid_t child;
    assert(!pipe(started)); child = fork(); assert(child >= 0);
    if (!child) owner(directory, lock, started[1]);
    assert(read(started[0], &byte, 1) == 1);
    while (!finished(id)) { }
    assert(waitpid(child, &status, 0) == child && !status); close(started[0]); close(started[1]);
}
static void lost(const char *id, const char *field, const char *expected) {
    json_object *response = task_status(id);
    assert(!strcmp(f_string(f_field(f_field(response, "data"), "runtime"), field), expected)); json_object_put(response);
}
/* A task that ends while its status is being read has ended; only one whose
 * owner is gone and left it unfinished has an unknown outcome. */
static void ending_task(void) {
    char root[F_PATH], directory[F_PATH], lock[F_PATH], id[70]; json_object *accepted; int round;
    memcpy(id, "task_", 5); memset(id + 5, 'a', 64); id[69] = '\0';
    assert(!task_store_root(root) && !f_path(directory, sizeof(directory), root, id) && !mkdir(directory, 0700));
    assert(!f_path(lock, sizeof(lock), directory, "owner.lock"));
    accepted = f_parse("{\"schema_version\":1,\"project\":\"/p\",\"project_id\":\"p\",\"submission_key\":\"k\",\"accepted_at\":1}");
    f_string_add(accepted, "task_id", id); f_string_add(accepted, "spec_sha256", id + 5);
    assert(!task_write_json(directory, "acceptance.json", accepted, true)); json_object_put(accepted);
    for (round = 0; round < 400; round++) end_under_read(id, directory, lock);
    record(directory, RUNNING); lost(id, "state", "outcome_unknown");
    record(directory, SEALING); lost(id, "result_state", "unknown");
}
int main(void) {
    char dir[] = "/tmp/hydra-task-unit.XXXXXX";
    assert(mkdtemp(dir)); f_home = dir; f_hydra = "hydra";
    validation(); specification_alone(dir); exact_source(dir); ending_task(); assert(!f_remove_tree(dir));
    puts("Task specification bounds and independently fetched exact-source bundle passed; a task that ends under a status read is not reported lost"); return 0;
}
