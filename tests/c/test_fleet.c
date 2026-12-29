#include "fleet/worktree/leftover.h"
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/support/sha256_blocks.h"
#include "fleet/transport/remote.h"
#include "fleet/transport/server.h"
#include "fleet/transport/bundle.h"
#include "fleet/enrollment/enrollment.h"
#include "fleet/enrollment/receiver.h"
#include "fleet/placement/placement.h"
#include "fleet/revocation/revocation.h"
#include "fleet/task/task_control.h"
#include "fleet/agent/agent.h"
#include "fleet/workflow/workflow_drive.h"
#include "fleet/fleet.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
const char *f_home, *f_hydra;
static void observe_stdout(void *context, const char *text, size_t size) {
    size_t *observed = context;
    assert(size >= *observed && size <= 6);
    assert(!memcmp(text, "output", size));
    *observed = size;
}
static void capture_streams(void) {
    FILE *out = tmpfile(), *err = tmpfile();
    struct f_capture cap = {0};
    struct f_control control = {0};
    size_t observed = 0;
    char bytes[4] = {0};
    char *command[] = {(char *)"sh", (char *)"-c",
        (char *)"printf output; exec 1>&-; printf error >&2; exit 7", NULL};
    assert(out && err);
    control.log_fd[0] = fileno(out); control.log_fd[1] = fileno(err);
    control.remaining[0] = 2; control.remaining[1] = 3;
    control.observe = observe_stdout; control.context = &observed;
    assert(!f_run_controlled(command, NULL, 0, 2, &cap, &control));
    assert(cap.status == 7 && cap.out_bytes == 6 && cap.err_bytes == 5);
    assert(!strcmp(cap.out, "output") && !strcmp(cap.err, "error"));
    assert(observed == 6 && control.truncated && !control.log_error);
    assert(fseek(out, 0, SEEK_SET) == 0);
    assert(fseek(err, 0, SEEK_SET) == 0);
    assert(fread(bytes, 1, sizeof(bytes), out) == 2 && !memcmp(bytes, "ou", 2));
    assert(fread(bytes, 1, sizeof(bytes), err) == 3 && !memcmp(bytes, "err", 3));
    fclose(out); fclose(err); f_capture_free(&cap);
}
static void capture_partial_input(void) {
    struct f_capture cap = {0};
    char *short_read[] = {"sh", "-c", "dd bs=1 count=3 2>/dev/null", NULL};
    assert(!f_run(short_read, "longer input", 12, 2, &cap));
    assert(cap.in_bytes == 3 && cap.out_bytes == 3 && !cap.input_complete && cap.measurement_complete);
    f_capture_free(&cap);
    char *no_read[] = {"sh", "-c", "exit 7", NULL};
    assert(!f_run(no_read, "unsent", 6, 2, &cap));
    assert(cap.status == 7 && cap.in_bytes == 0 && cap.out_bytes == 0 && !cap.input_complete && cap.measurement_complete);
    f_capture_free(&cap);
}
/* A descendant that outlives the command (an OpenSSH ControlPersist master
 * does) may keep the pipes open; the command's own exit ends the capture. */
static void capture_exited_leader(void) {
    struct f_capture cap = {0};
    char *command[] = {"sh", "-c", "printf done; printf note >&2; sleep 6 & exit 3", NULL};
    time_t started = time(NULL);
    assert(!f_run(command, NULL, 0, 30, &cap));
    assert(time(NULL) - started <= 4);
    assert(cap.status == 3 && !cap.timeout && !strcmp(cap.out, "done") && !strcmp(cap.err, "note"));
    f_capture_free(&cap);
}
/* OpenSSH's own reason is the last line that is not -v chatter or a banner. */
static void ssh_reasons(void) {
    char reason[128];
    f_ssh_reason("OpenSSH_9.9p1, LibreSSL 3.3.6\ndebug1: Reading configuration data /x\n"
                 "ssh: Could not resolve hostname u10: nodename nor servname provided\r\ndebug2: done\n", reason, sizeof(reason));
    assert(!strcmp(reason, "ssh: Could not resolve hostname u10: nodename nor servname provided"));
    f_ssh_reason("debug1: x\nuser@h: Permission denied (publickey).\nConnection to h closed.\n", reason, sizeof(reason));
    assert(!strcmp(reason, "user@h: Permission denied (publickey)."));
    f_ssh_reason("Connection to h closed by remote host.\n", reason, sizeof(reason));
    assert(!strcmp(reason, "Connection to h closed by remote host."));
    f_ssh_reason("debug1: only chatter\nTransferred: sent 1, received 2 bytes\n", reason, sizeof(reason));
    assert(!reason[0]);
    f_ssh_reason("bad\033[31m line\n", reason, 6);
    assert(!strcmp(reason, "bad?["));
}
/* Multibyte UTF-8 parses on every json-c version; malformed UTF-8 never does. */
static void json_utf8(void) {
    json_object *obj;
    obj = f_parse("{\"a\":\"caf\xc3\xa9 \xe2\x9a\xa0 \xf0\x9f\x98\x80\"}");
    assert(obj && !strcmp(f_string(obj, "a"), "caf\xc3\xa9 \xe2\x9a\xa0 \xf0\x9f\x98\x80")); json_object_put(obj);
    assert(!f_parse("{\"a\":\"\xff\"}")); assert(!f_parse("{\"a\":\"\xe2\x9a\"}"));
    assert(!f_parse("{\"a\":\"\x80\"}")); assert(!f_parse("{\"a\":\"x\xc3"));
    assert(!f_parse("{\"a\":\"\xc0\x80\"}")); assert(!f_parse("{\"a\":\"\xed\xa0\x80\"}"));
    assert(!f_parse("{\"a\":\"\xf4\x90\x80\x80\"}")); assert(!f_parse("{\"\xc3\xa9\":1,\xc3\xa9}"));
    obj = f_parse("{\"\xc3\xa9\":\"q\\\"\xc3\xa9\\\\\xe2\x9a\xa0\"}");
    assert(obj && !strcmp(f_string(obj, "\xc3\xa9"), "q\"\xc3\xa9\\\xe2\x9a\xa0")); json_object_put(obj);
}
#include "test_fleet_attention.inc"
#include "test_fleet_discovery.inc"
#include "test_fleet_sha256.inc"
#include "test_fleet_capture.inc"
#include "test_fleet_durable.inc"
#include "test_fleet_syncs.inc"
#include "test_fleet_admission.inc"
/* Hydra 2.x to 5.x share fleet protocol 1; other majors are refused. */
static void handshake_versions(void) {
    const char *accepted[] = {"2.1.0", "3.0.0", "4.0.0", "5.0.0"}, *refused[] = {"1.9.0", "6.0.0", "50.0.0"};
    size_t i;
    for (i = 0; i < 7; i++) {
        const char *version = i < 4 ? accepted[i] : refused[i - 4];
        char text[256];
        json_object *data;
        (void)snprintf(text, sizeof(text), "{\"hydra_version\":\"%s\",\"fleet_protocol\":1,\"state_schema\":2,"
                       "\"event_schema\":1,\"json_schema\":1,\"capabilities\":[]}", version);
        assert((data = f_parse(text)));
        assert(f_handshake_compatible(data) == (i < 4));
        json_object_put(data);
    }
}
static void leftover_word_cases(void) {
    struct leftover rows[2] = {{.branch = "feature/x", .path = "/w/head_ab", .sized = true, .kib = 1536}, {.branch = "-", .path = "/w/head_cd", .dirty = true}};
    struct leftovers left = {rows, 2}; char size[32], *text;
    leftover_size(&rows[0], size); assert(!strcmp(size, "1.5 MiB"));
    leftover_size(&rows[1], size); assert(!strcmp(size, "size unknown"));
    text = leftovers_summary(&left);
    assert(!strcmp(text, "2 leftover worktrees from removed tasks, at least 1.5 MiB (1 size unknown); no uncommitted changes in 1, uncommitted changes in 1")); free(text);
    left.rows = &rows[1]; left.count = 1; text = leftovers_summary(&left);
    assert(!strcmp(text, "1 leftover worktree from removed tasks, size unknown; uncommitted changes in 1")); free(text);
    rows[1] = (struct leftover){.branch = "b", .path = "/w/head_ef", .sized = true, .kib = 314573}; rows[0].kib = 1048576; left.rows = rows; left.count = 2;
    text = leftovers_summary(&left); assert(!strcmp(text, "2 leftover worktrees from removed tasks, 1.3 GiB; no uncommitted changes in 2")); free(text);
}
int main(void) {
    char dir[] = "/tmp/hydra-fleet-unit.XXXXXX", path[F_PATH]; json_object *obj, *bundle, *files, *file, *result;
    struct f_capture cap = {0}; char *quoted, *text;
    char *echo[] = {(char *)"sh", (char *)"-c", (char *)"cat; printf error >&2", NULL};
    char *hang[] = {(char *)"sleep", (char *)"10", NULL};
    assert(mkdtemp(dir)); f_home = dir; f_hydra = "hydra";
    capture_streams();
    sha256_vectors(dir);
    capture_growth(dir);
    durable_writes(dir);
    durable_helper(dir);
    durable_append(dir);
    durable_remote_alias(dir);
    durable_enrollment(dir);
    durable_task_records(dir);
    durable_collection(dir);
    durable_markers(dir);
    sync_helper(dir);
    sync_install(dir);
    sync_import(dir);
    sync_retain(dir);
    sync_removals(dir);
    admission_wait(dir);
    handshake_versions();
    assert(!f_parse("{broken}")); assert(!f_parse("{} {}")); assert(!f_parse("{\"a\":NaN}"));
    obj = f_parse("{\"a\":\"x\\u0000y\"}"); assert(obj && !f_string(obj, "a")); json_object_put(obj);
    json_utf8();
    quoted = f_quote("a'b;$(touch nope)"); assert(quoted && !strcmp(quoted, "'a'\\''b;$(touch nope)'")); free(quoted);
    assert(!f_target("-oProxyCommand=evil") && !f_target("host;evil") && f_target("ubuntu@example.test"));
    assert(!f_run(echo, "literal input", 13, 2, &cap));
    assert(cap.status == 0 && cap.in_bytes == 13 && cap.input_complete && !strcmp(cap.out, "literal input") && !strcmp(cap.err, "error")); f_capture_free(&cap);
    capture_partial_input();
    capture_exited_leader();
    capture_prompt_reap(dir);
    capture_closed_guarantees();
    ssh_reasons();
    assert(!f_run(hang, NULL, 0, 1, &cap) && cap.timeout && cap.status == 124); f_capture_free(&cap);
    bundle = json_object_new_object(); files = json_object_new_array(); file = json_object_new_object();
    json_object_object_add(bundle, "schema_version", json_object_new_int(1)); f_string_add(bundle, "kind", "config");
    f_string_add(file, "path", "../outside"); f_string_add(file, "hex", "6162");
    json_object_array_add(files, file); json_object_object_add(bundle, "files", files);
    result = f_bundle_import(dir, bundle); assert(!json_object_get_boolean(f_field(result, "ok"))); json_object_put(result);
    f_string_add(file, "path", "config.yml");
    result = f_bundle_import(dir, bundle); assert(json_object_get_boolean(f_field(result, "ok"))); json_object_put(result);
    assert(!f_path(path, sizeof(path), dir, ".hydra/config.yml")); text = f_read(path, 100); assert(text && !strcmp(text, "ab")); free(text);
    result = f_bundle_import(dir, bundle); assert(!json_object_get_boolean(f_field(result, "ok"))); json_object_put(result);
    f_string_add(bundle, "kind", "history"); f_string_add(file, "path", "owner-pid");
    result = f_bundle_import(dir, bundle); assert(!json_object_get_boolean(f_field(result, "ok"))); json_object_put(result); json_object_put(bundle);
    obj = f_parse("{\"protocol\":1,\"action\":\"doctor\",\"args\":[\"--fix\"]}");
    result = f_serve(obj); assert(!json_object_get_boolean(f_field(result, "ok"))); json_object_put(result); json_object_put(obj);
    test_attention();
    test_attention_unknowns();
    test_attention_failures();
    test_attention_cap();
    test_discovery_units();
    leftover_word_cases();
    obj = f_parse("{\"protocol\":\"1\",\"action\":\"handshake\"}");
    result = f_serve(obj); assert(!json_object_get_boolean(f_field(result, "ok"))); json_object_put(result); json_object_put(obj);
    obj = f_parse("{\"protocol\":1,\"action\":\"doctor\",\"args\":{}}");
    result = f_serve(obj); assert(!json_object_get_boolean(f_field(result, "ok"))); json_object_put(result); json_object_put(obj);
    assert(!f_remove_tree(dir)); puts("Fleet JSON, process deadlines, and bundle boundaries passed"); return 0;
}
