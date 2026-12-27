#define _XOPEN_SOURCE 700
#include "fleet/agent/agent.h"
#include "fleet/plan/plan.h"
#include "fleet/retention/retention.h"
#include "fleet/setup/setup.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/task/task.h"
#include "fleet/workflow/workflow_drive.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Fleet code at its bounds: long runs, big files, many steps, and work that
 * stopped between two writes. */
const char *f_home, *f_hydra = "hydra";
static char root[F_PATH];

static void put(const char *directory, const char *name, const char *text) {
    char path[F_PATH];
    assert(!f_mkdirs(directory) && !f_path(path, sizeof(path), directory, name) && !f_write(path, text, strlen(text), true));
}
static void under(char out[F_PATH], const char *name) { assert(!f_path(out, F_PATH, root, name)); }

/* A long run repeats its session on every line; neither that nor the bound
 * on recorded events makes its output malformed. */
static void long_agent_run(void) {
    static const char tool[] = "{\"type\":\"tool_use\",\"sessionID\":\"one\"}\n", text[] = "{\"type\":\"text\",\"sessionID\":\"one\",\"part\":{\"text\":\"x\"}}\n";
    struct agent_stream stream = {0}; size_t size = 0; char *lines = malloc(1500 * (sizeof(tool) + sizeof(text)));
    assert(lines);
    for (int i = 0; i < 1500; i++) { memcpy(lines + size, tool, sizeof(tool) - 1); size += sizeof(tool) - 1; }
    stream.adapter = "opencode-jsonl"; stream.events = json_object_new_array();
    agent_observe(&stream, lines, size);
    assert(!stream.malformed && !stream.events_truncated && json_object_array_length(stream.events) == 1);
    for (int i = 0; i < 1500; i++) { memcpy(lines + size, text, sizeof(text) - 1); size += sizeof(text) - 1; }
    agent_observe(&stream, lines, size);
    assert(!stream.malformed && stream.events_truncated && json_object_array_length(stream.events) == AGENT_EVENTS);
    assert(stream.answer && !strcmp(stream.answer, "x"));
    free(lines); free(stream.answer); json_object_put(stream.events); json_object_put(stream.usage);
}
static void agent_settings(void) {
    char home[F_PATH]; json_object *profile = f_parse("{\"executable\":\"codex\"}"), *args = json_object_new_array(), *record;
    json_object *receipt = f_parse("{\"configuration\":{\"model\":{\"value\":\"asked\"},\"reasoning_effort\":{\"value\":\"high\"}}}");
    under(home, "codex");
    put(home, "config.toml", "model = \"gpt\\\"x\"\nmodel_reasoning_effort = \"low\"\n");
    assert(!setenv("CODEX_HOME", home, 1));
    record = agent_configuration(profile, args);
    assert(!f_field(record, "model") && !strcmp(f_string(f_field(record, "reasoning_effort"), "value"), "low"));
    assert(!strcmp(agent_receipt_setting(receipt, "model"), "asked") && !strcmp(agent_receipt_setting(receipt, "reasoning_effort"), "high"));
    f_string_add(receipt, "observed_model", "answered");
    assert(!strcmp(agent_receipt_setting(receipt, "model"), "answered"));
    json_object_put(record); json_object_put(receipt); json_object_put(args); json_object_put(profile);
}
static void finished_step(const char *run, const char *step, const char *commit) {
    char directory[F_PATH], attempt[F_PATH];
    assert(snprintf(directory, sizeof(directory), "%s/steps/%s", run, step) < (int)sizeof(directory) && !f_path(attempt, sizeof(attempt), directory, "attempt-1"));
    put(directory, "state", "succeeded\n"); put(directory, "authoritative-attempt", "1\n"); put(attempt, "commit", commit);
}
/* The last agent step to run decides, whatever the order of the list. */
static void unordered_plan(void) {
    char run[F_PATH], commit[65]; json_object *plan = f_parse(
        "{\"checks\":[],\"steps\":[{\"id\":\"second\",\"kind\":\"exec\",\"needs\":[\"first\"],\"args\":{\"head\":\"w\",\"profile\":\"codex\"}},"
        "{\"id\":\"first\",\"kind\":\"exec\",\"needs\":[],\"args\":{\"head\":\"w\",\"profile\":\"codex\"}}]}");
    under(run, "run");
    finished_step(run, "first", "1111111111111111111111111111111111111111\n");
    finished_step(run, "second", "2222222222222222222222222222222222222222\n");
    /* No check covers the last agent step, so its commit is not verified. */
    assert(plan_head_commit(run, plan, "w", commit) == -3 && commit[0] == '2');
    /* A check between the two agent steps does not cover the second. */
    json_object_object_add(plan, "checks", f_parse_value("[{\"id\":\"c\",\"step\":\"check\",\"input\":\"subject\"}]"));
    json_object_array_add(f_field(plan, "steps"), f_parse("{\"id\":\"check\",\"kind\":\"exec\",\"role\":\"verify\",\"needs\":[\"first\"],\"args\":{\"head\":\"w\",\"argv\":[\"true\"]}}"));
    assert(plan_head_commit(run, plan, "w", commit) == -3);
    json_object *check = json_object_array_get_idx(f_field(plan, "steps"), 2);
    json_object_object_add(check, "needs", f_parse_value("[\"second\"]"));
    assert(!plan_head_commit(run, plan, "w", commit));
    /* On another head the check must examine what the last agent step left. */
    f_string_add(f_field(check, "args"), "head", "v");
    json_object_object_add(plan, "data", f_parse("{\"steps\":{\"check\":{\"inputs\":{\"subject\":{\"step\":\"first\",\"output\":\"commit\"}}}}}"));
    assert(plan_head_commit(run, plan, "w", commit) == -3);
    json_object_object_add(plan, "data", f_parse("{\"steps\":{\"check\":{\"inputs\":{\"subject\":{\"step\":\"second\",\"output\":\"commit\"}}}}}"));
    assert(!plan_head_commit(run, plan, "w", commit));
    /* Checking the branch that merged this one does not verify this one. */
    json_object_array_add(f_field(plan, "steps"), f_parse("{\"id\":\"join\",\"kind\":\"exec\",\"needs\":[\"second\"],\"args\":{\"head\":\"j\",\"profile\":\"codex\"}}"));
    json_object_object_add(check, "needs", f_parse_value("[\"join\"]"));
    json_object_object_add(plan, "data", f_parse("{\"steps\":{\"check\":{\"inputs\":{\"subject\":{\"step\":\"join\",\"output\":\"commit\"}}}}}"));
    finished_step(run, "join", "3333333333333333333333333333333333333333\n");
    assert(plan_head_commit(run, plan, "w", commit) == -3 && commit[0] == '2');
    assert(!plan_head_commit(run, plan, "j", commit) && commit[0] == '3');
    json_object_put(plan);
}
static void many_dependencies(void) {
    char run[F_PATH], graph[16384] = ""; size_t used = 0; struct wdr_run loaded;
    under(run, "wide");
    for (int i = 0; i < 200; i++) used += (size_t)snprintf(graph + used, sizeof(graph) - used, "step\ts%d\texec\t-\n", i);
    used += (size_t)snprintf(graph + used, sizeof(graph) - used, "step\tjoin\texec\t");
    for (int i = 0; i < 200; i++) used += (size_t)snprintf(graph + used, sizeof(graph) - used, "%ss%d", i ? "," : "", i);
    snprintf(graph + used, sizeof(graph) - used, "\n");
    put(run, "graph.tsv", graph);
    assert(!wdr_load(&loaded, run) && loaded.count == 201 && loaded.steps[200].dep_count == 200 && loaded.steps[200].deps[199] == 199);
    wdr_free(&loaded);
}
static void large_evidence(void) {
    char directory[F_PATH], path[F_PATH], digest[65], again[65]; int fd, dir;
    under(directory, "evidence"); assert(!f_mkdirs(directory) && !f_path(path, sizeof(path), directory, "stdout"));
    fd = open(path, O_CREAT | O_WRONLY, 0600); assert(fd >= 0 && !ftruncate(fd, 20 * 1024 * 1024) && !close(fd));
    dir = open(directory, O_RDONLY); assert(dir >= 0);
    assert(!rt_hash_at(dir, "stdout", digest) && !f_sha256_path(path, again) && !strcmp(digest, again));
    close(dir);
}
/* An accepted task with the given letter as its digest. */
static void stored_task(char letter, const char *state, char id[70], char digest[65], char directory[F_PATH]) {
    char tasks[F_PATH], accepted[1024];
    memset(digest, letter, 64); digest[64] = '\0'; snprintf(id, 70, "task_%s", digest);
    assert(!task_store_root(tasks) && !f_path(directory, F_PATH, tasks, id) && !mkdir(directory, 0700));
    snprintf(accepted, sizeof(accepted), "{\"schema_version\":1,\"task_id\":\"%s\",\"spec_sha256\":\"%s\",\"project\":\"p\",\"project_id\":\"project_a\","
             "\"submission_key\":\"key\",\"accepted_at\":1}", id, digest);
    put(directory, "acceptance.json", accepted); put(directory, "state.json", state);
    snprintf(accepted, sizeof(accepted), "{\"spec_sha256\":\"%s\",\"spec\":{\"schema_version\":1,\"host\":\"box\",\"project\":\"/p\",\"source\":{\"commit\":\"%.40s\","
             "\"bundle_sha256\":\"%s\"},\"work\":{\"kind\":\"exec\",\"argv\":[\"true\"]},\"inputs\":[],\"outputs\":[],\"capabilities\":[\"exec\"],\"completion\":\"command-exit\","
             "\"limits\":{\"transport_seconds\":30,\"queue_seconds\":60,\"startup_seconds\":60,\"execution_seconds\":120,\"cancellation_seconds\":10,\"log_bytes\":4096,\"artifact_bytes\":4096}}}", digest, digest, digest);
    put(directory, "package.json", accepted);
}
/* A reader that knows only its cursor gets through a log longer than one
 * scan with the offsets it is given. */
static void long_event_log(void) {
    char run[F_PATH], path[F_PATH], id[70], digest[65]; FILE *log;
    json_object *request = json_object_new_object();
    int64_t cursor = 5000;
    stored_task('b', "{\"schema_version\":1,\"state\":\"succeeded\",\"launch_intent\":\"started\",\"exit_status\":0,\"work_kind\":\"workflow\","
                     "\"execution_project_id\":\"project_a\",\"run_id\":\"run_a\"}", id, digest, path);
    under(run, "home/state/v2/projects/project_a/workflows/runs/run_a");
    assert(!f_mkdirs(run) && !f_path(path, sizeof(path), run, "events.jsonl") && (log = fopen(path, "w")));
    for (int i = 1; i <= 6000; i++) fprintf(log, "{\"schema_version\":1,\"sequence\":%d,\"type\":\"step.state_changed\",\"padding\":\"%040d\"}\n", i, i);
    assert(!fclose(log));
    json_object_object_add(request, "cursor", json_object_new_int64(cursor));
    for (int i = 0; i < 64 && cursor < 6000; i++) {
        json_object *data = task_observation(id, request), *stream = f_field(f_field(data, "data"), "event_observation");
        if (!stream) fprintf(stderr, "%s\n", json_object_to_json_string(data));
        assert(stream);
        assert(!json_object_get_boolean(f_field(stream, "stream_reset")));
        cursor = json_object_get_int64(f_field(stream, "next_cursor"));
        json_object_object_add(request, "cursor", json_object_new_int64(cursor));
        json_object_object_add(request, "byte_offset", json_object_get(f_field(stream, "next_byte_offset")));
        json_object_put(data);
    }
    assert(cursor == 6000);
    json_object_put(request);
}
/* A withdrawal that stopped after its own record still counts: nothing
 * starts, and withdrawing again completes it. */
static void interrupted_withdrawal(void) {
    char directory[F_PATH], id[70], digest[65]; json_object *result;
    stored_task('a', "{\"schema_version\":1,\"state\":\"accepted\",\"launch_intent\":\"pending\"}", id, digest, directory);
    put(directory, "withdrawal.json", "{\"schema_version\":1,\"withdrawn_at\":1,\"assignment_generation\":1}");
    result = task_start(id, digest);
    assert(!strcmp(f_string(f_field(result, "error"), "code"), "withdrawn")); json_object_put(result);
    result = task_withdraw(id);
    assert(!strcmp(f_string(f_field(f_field(result, "data"), "runtime"), "state"), "withdrawn")); json_object_put(result);
    result = task_cancel(id);
    assert(!strcmp(f_string(f_field(f_field(result, "data"), "runtime"), "cancel_response"), "already_terminal")); json_object_put(result);
}
/* The first record written for an enrolled alias already is an upgrade. */
static void enrolled_alias_setup(void) {
    struct f_remote alias = {0}; struct setup_ctx ctx = {0}; json_object *record;
    f_copy(alias.name, sizeof(alias.name), "box"); f_copy(alias.target, sizeof(alias.target), "host.invalid");
    f_copy(alias.hydra, sizeof(alias.hydra), "/opt/hydra/bin/hydra"); f_copy(alias.home, sizeof(alias.home), "/srv/hydra");
    assert(!setup_state_open_alias(&ctx, &alias));
    record = f_read_json(ctx.path, 65536);
    assert(!strcmp(f_string(f_field(record, "upgrade"), "hydra"), alias.hydra) && !strcmp(f_string(f_field(record, "remote"), "home"), alias.home));
    json_object_put(record); setup_state_close(&ctx);
}
static struct f_capture failed_ssh(int status, const char *log, const char *err) {
    struct f_capture cap = {0};
    cap.status = status; cap.log = strdup(log); cap.err = malloc(strlen(log) + strlen(err) + 1);
    assert(cap.log && cap.err); strcpy(cap.err, log); strcat(cap.err, err); return cap;
}
/* After the login, what the host prints says nothing about the login. */
static void login_failures(void) {
    static const char in[] = "Authenticated to host ([::1]:22) using \"publickey\".\n", denied[] = "Permission denied (publickey).\n";
    static const struct { int status; const char *log, *err, *code; } cases[] = {
        {255, denied, "", "authentication_failed"}, {255, "", denied, "authentication_failed"}, {255, in, denied, "offline"},
        {1, "", denied, "remote_failed"}, {255, "Host key verification failed.\n", "", "host_key_failed"}, {255, in, "Host key verification failed.\n", "offline"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct f_capture cap = failed_ssh(cases[i].status, cases[i].log, cases[i].err);
        assert(!strcmp(f_transport_code(&cap), cases[i].code)); f_capture_free(&cap);
    }
}
/* On a disk that ignores letter case Build.json opens build.json. */
static void stored_names(void) {
    char directory[F_PATH], path[F_PATH];
    under(directory, "remotes"); assert(!f_mkdirs(directory) && !f_path(path, sizeof(path), directory, "build.json") && !f_write(path, "{}", 2, false));
    assert(f_remote_stored(directory, "build.json") && !f_remote_stored(directory, "Build.json") && !f_remote_stored(path, "build.json"));
}
int main(void) {
    char home[F_PATH]; const char *base = getenv("TMPDIR");
    assert(snprintf(root, sizeof(root), "%s/hydra-fleet-edges.XXXXXX", base && *base ? base : "/tmp") < (int)sizeof(root) && mkdtemp(root));
    under(home, "home"); assert(!f_mkdirs(home)); f_home = home; assert(!unsetenv("HYDRA_STATE_V2_ROOT"));
    long_agent_run(); agent_settings(); unordered_plan(); many_dependencies(); large_evidence();
    long_event_log(); interrupted_withdrawal(); enrolled_alias_setup();
    login_failures(); stored_names();
    assert(!f_remove_tree(root));
    puts("ok fleet edges");
    return 0;
}
