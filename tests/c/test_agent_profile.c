#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process_control.h"
#include "fleet/agent/agent.h"
#include <assert.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *f_home, *f_hydra;
static void retention(const char *root) {
    struct f_capture capture = {0}; char run[32], path[F_PATH]; size_t i, count = 0; struct stat st;
    capture.out = calloc(AGENT_OUTPUT_LIMIT + 7, 1); assert(capture.out); capture.out_bytes = AGENT_OUTPUT_LIMIT + 7;
    for (i = 0; i < 11; i++) { snprintf(run, sizeof(run), "run_%zu", i); assert(!agent_retain(root, run, &capture)); }
    assert(!f_path(path, sizeof(path), root, "agent-payloads")); DIR *dir = opendir(path); assert(dir); struct dirent *entry;
    while ((entry = readdir(dir))) if (!strncmp(entry->d_name, "run_", 4)) count++;
    closedir(dir); assert(count == 10);
    assert(!f_path(path, sizeof(path), root, "agent-payloads/run_10/stdout")); assert(!stat(path, &st)); assert(st.st_size == AGENT_OUTPUT_LIMIT);
    f_capture_free(&capture);
}
static void decoders(void) {
    const char *names[] = {"canonical-jsonl", "codex-jsonl", "claude-jsonl", "pi-jsonl", "opencode-jsonl", "agy-jsonl", "cursor-jsonl", NULL}; size_t i;
    for (i = 0; names[i]; i++) {
        char path[F_PATH], line[32770]; size_t sessions = 0, answers = 0, usages = 0;
        assert(snprintf(path, sizeof(path), "tests/fixtures/agents/%s.jsonl", names[i]) < (int)sizeof(path));
        FILE *input = fopen(path, "r"); assert(input);
        while (fgets(line, sizeof(line), input)) {
            json_object *value = f_parse(line); struct agent_event event;
            assert(agent_decode(names[i], value, &event) == 1);
            if (event.session) { assert(!strcmp(event.session, "fixture-session")); sessions++; }
            if (event.text) { assert(!strcmp(event.text, "fixture artifact")); answers++; }
            if (event.usage) { assert(f_number_is(event.usage, "input_tokens", 17)); assert(f_number_is(event.usage, "output_tokens", 3)); usages++; }
            json_object_put(event.usage); json_object_put(value);
        }
        assert(!ferror(input)); fclose(input); assert(sessions && answers == 1 && usages == (strcmp(names[i], "cursor-jsonl") ? 1u : 0u));
    }
    const char *invalid[] = {"{}", "{\"schema_version\":1,\"type\":\"outcome\",\"status\":\"done\"}",
        "{\"schema_version\":1,\"type\":\"usage\",\"usage\":{\"input_tokens\":-1}}",
        "{\"schema_version\":1,\"type\":\"observation\",\"status\":\"verified\"}", NULL};
    for (i = 0; invalid[i]; i++) {
        json_object *value = f_parse(invalid[i]); struct agent_event event;
        assert(agent_decode("canonical-jsonl", value, &event) == -1); json_object_put(event.usage); json_object_put(value);
    }
}
static void provider_failures(void) {
    const struct { const char *adapter, *json; int decoded; } cases[] = {
        {"agy-jsonl", "{\"event\":\"step_update\",\"step_update\":{\"text_delta\":\"partial\"}}", 0},
        {"agy-jsonl", "{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\"}}", -1},
        {"agy-jsonl", "{\"event\":\"result\",\"result\":{\"status\":\"unexpected\"}}", -1},
        {"agy-jsonl", "{\"event\":\"init\",\"conversation_id\":\"\"}", -1},
        {"cursor-jsonl", "{\"type\":\"assistant\",\"message\":{\"content\":[]}}", 0},
        {"cursor-jsonl", "{\"type\":\"result\",\"is_error\":\"false\"}", -1},
        {"cursor-jsonl", "{\"type\":\"result\",\"is_error\":false,\"session_id\":\"recorded\"}", -1},
        {"claude-jsonl", "{\"type\":\"result\"}", -1},
        {"claude-jsonl", "{\"type\":\"result\",\"is_error\":false}", -1},
        {"claude-jsonl", "{\"type\":\"result\",\"is_error\":\"false\"}", -1},
        {NULL, NULL, 0}
    };
    const char *statuses[] = {"ERROR", "CANCELED", "INTERRUPTED", "INVALID", "WAITING", "RUNNING", NULL};
    size_t i; struct agent_event event;
    for (i = 0; cases[i].adapter; i++) {
        json_object *input = f_parse(cases[i].json);
        assert(agent_decode(cases[i].adapter, input, &event) == cases[i].decoded);
        assert(!event.text); json_object_put(event.usage); json_object_put(input);
    }
    for (i = 0; statuses[i]; i++) {
        json_object *input = f_parse("{\"event\":\"result\",\"result\":{}}");
        f_string_add(f_field(input, "result"), "status", statuses[i]);
        assert(agent_decode("agy-jsonl", input, &event) == 1);
        assert(!strcmp(event.status, "failed")); assert(!event.session);
        assert(!f_field(event.usage, "input_tokens"));
        json_object_put(event.usage); json_object_put(input);
    }
    json_object *input = f_parse("{\"type\":\"result\",\"is_error\":true,\"session_id\":\"\"}");
    assert(agent_decode("cursor-jsonl", input, &event) == 1);
    assert(!strcmp(event.status, "failed") && !event.usage && !event.session);
    json_object_put(input);
    input = f_parse("{\"type\":\"result\",\"is_error\":true}");
    assert(agent_decode("claude-jsonl", input, &event) == 1);
    assert(!strcmp(event.status, "failed") && !event.text);
    json_object_put(event.usage); json_object_put(input);
}
static struct agent_stream observed(const char *adapter, const char *lines) {
    struct agent_stream stream = {0};
    stream.adapter = adapter; stream.events = json_object_new_array();
    agent_observe(&stream, lines, strlen(lines)); assert(!stream.malformed); return stream;
}
static void released(struct agent_stream *stream) {
    free(stream->answer); json_object_put(stream->events); json_object_put(stream->usage);
}
/* The last word of the provider counts: some errors it gets over by itself. */
static void how_work_ends(void) {
    static const struct { const char *adapter, *lines; enum agent_end ended; } runs[] = {
        {"codex-jsonl", "{\"type\":\"error\"}\n{\"type\":\"turn.completed\",\"usage\":{}}\n", AGENT_ENDED_WELL},
        {"codex-jsonl", "{\"type\":\"error\"}\n{\"type\":\"turn.failed\"}\n", AGENT_ENDED_BADLY},
        {"codex-jsonl", "{\"type\":\"turn.started\"}\n", AGENT_NOT_ENDED},
        {"claude-jsonl", "{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"s\"}\n", AGENT_NOT_ENDED},
        {"claude-jsonl", "{\"type\":\"result\",\"is_error\":false,\"result\":\"x\"}\n", AGENT_ENDED_WELL},
        {"cursor-jsonl", "{\"type\":\"error\"}\n{\"type\":\"result\",\"is_error\":false,\"result\":\"x\",\"session_id\":\"s\"}\n", AGENT_ENDED_WELL},
        {"agy-jsonl", "{\"event\":\"init\",\"conversation_id\":\"s\"}\n", AGENT_NOT_ENDED},
        {"pi-jsonl", "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\",\"stopReason\":\"error\"}}\n{\"type\":\"agent_end\"}\n", AGENT_ENDED_BADLY},
        {"pi-jsonl", "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\",\"stopReason\":\"error\"}}\n"
            "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\",\"stopReason\":\"stop\"}}\n", AGENT_ENDED_WELL},
        {"pi-jsonl", "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\",\"stopReason\":\"toolUse\"}}\n", AGENT_NOT_ENDED},
        {"opencode-jsonl", "{\"type\":\"step_finish\",\"part\":{\"reason\":\"tool-calls\"}}\n", AGENT_NOT_ENDED},
        {"opencode-jsonl", "{\"type\":\"step_finish\",\"part\":{\"reason\":\"stop\"}}\n", AGENT_ENDED_WELL},
    };
    f_hydra = "true";
    for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
        struct agent_stream stream = observed(runs[i].adapter, runs[i].lines);
        assert(stream.ended == runs[i].ended && agent_unfinished(&stream) == (runs[i].ended == AGENT_NOT_ENDED));
        released(&stream);
    }
    struct agent_stream stream = observed("canonical-jsonl", "{\"schema_version\":1,\"type\":\"observation\",\"status\":\"running\"}\n");
    assert(!agent_unfinished(&stream)); released(&stream);
    f_hydra = "hydra";
}
static void usage_is(const char *adapter, const char *lines, int input, int output, int cached, double cost) {
    struct agent_stream stream = observed(adapter, lines);
    assert(f_number_is(stream.usage, "input_tokens", input) && f_number_is(stream.usage, "output_tokens", output));
    assert(f_number_is(stream.usage, "cached_input_tokens", cached));
    assert(json_object_get_double(f_field(stream.usage, "cost_usd")) == cost); released(&stream);
}
/* Input includes the cache; what is told for each call is added up. */
static void usage_of_a_run(void) {
    f_hydra = "true";
    usage_is("claude-jsonl", "{\"type\":\"result\",\"is_error\":false,\"result\":\"x\",\"total_cost_usd\":1.25,\"usage\":{\"input_tokens\":4,"
        "\"cache_creation_input_tokens\":30,\"cache_read_input_tokens\":500,\"output_tokens\":9}}\n", 534, 9, 500, 1.25);
    usage_is("opencode-jsonl", "{\"type\":\"step_finish\",\"part\":{\"reason\":\"tool-calls\",\"cost\":0.5,\"tokens\":{\"input\":100,\"output\":10,\"cache\":{\"read\":5,\"write\":7}}}}\n"
        "{\"type\":\"step_finish\",\"part\":{\"cost\":0.25,\"tokens\":{\"input\":1,\"output\":2,\"cache\":{\"read\":3,\"write\":0}}}}\n", 116, 12, 8, 0.75);
    usage_is("pi-jsonl", "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\",\"usage\":{\"input\":10,\"output\":1,\"cacheRead\":20,\"cacheWrite\":30,\"cost\":{\"total\":0.5}}}}\n"
        "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\",\"usage\":{\"input\":1,\"output\":1,\"cacheRead\":0}}}\n", 61, 2, 20, 0.5);
    usage_is("codex-jsonl", "{\"type\":\"turn.completed\",\"usage\":{\"input_tokens\":9,\"output_tokens\":2,\"cached_input_tokens\":3}}\n", 9, 2, 3, 0);
    f_hydra = "hydra";
}
/* Receipts must reparse under strict UTF-8 validation. */
static json_object *excerpt_checked(const char *text, size_t size) {
    json_object *excerpt = agent_excerpt(text, size), *wrapped = json_object_new_object(), *parsed;
    assert(excerpt);
    json_object_object_add(wrapped, "excerpt", json_object_get(excerpt));
    parsed = f_parse(json_object_to_json_string_ext(wrapped, JSON_C_TO_STRING_PLAIN));
    assert(parsed && strlen(f_string(f_field(parsed, "excerpt"), "text")) <= AGENT_DIAGNOSTIC_LIMIT);
    json_object_put(parsed); json_object_put(wrapped); return excerpt;
}
static void excerpt_bounds(void) {
    char *large = malloc(AGENT_DIAGNOSTIC_LIMIT + 904); json_object *excerpt;
    assert(large && !agent_excerpt("", 0) && !agent_excerpt(NULL, 3));
    excerpt = excerpt_checked("trust required\n", 15);
    assert(!strcmp(f_string(excerpt, "text"), "trust required\n") && json_object_get_int(f_field(excerpt, "bytes")) == 15);
    assert(!json_object_get_boolean(f_field(excerpt, "truncated"))); json_object_put(excerpt);
    memset(large, 'x', AGENT_DIAGNOSTIC_LIMIT + 904);
    excerpt = excerpt_checked(large, AGENT_DIAGNOSTIC_LIMIT + 904);
    assert(strlen(f_string(excerpt, "text")) == AGENT_DIAGNOSTIC_LIMIT && json_object_get_boolean(f_field(excerpt, "truncated")));
    assert(json_object_get_int(f_field(excerpt, "bytes")) == (int)AGENT_DIAGNOSTIC_LIMIT + 904); json_object_put(excerpt);
    /* A multibyte character straddling the limit is dropped whole, never split. */
    memcpy(large + AGENT_DIAGNOSTIC_LIMIT - 1, "\xe2\x9a\xa0", 3);
    excerpt = excerpt_checked(large, AGENT_DIAGNOSTIC_LIMIT + 2);
    assert(strlen(f_string(excerpt, "text")) == AGENT_DIAGNOSTIC_LIMIT - 1 && json_object_get_boolean(f_field(excerpt, "truncated")));
    json_object_put(excerpt); free(large);
}
static void excerpt_encoding(void) {
    json_object *excerpt = excerpt_checked("a\xff\0b\xed\xa0\x80\xe2\x9a\xa0\xc3", 11);
    /* Invalid, surrogate, NUL and cut-off bytes become '?'; valid UTF-8 is kept. */
    assert(!strcmp(f_string(excerpt, "text"), "a??b???\xe2\x9a\xa0?"));
    assert(!json_object_get_boolean(f_field(excerpt, "truncated"))); json_object_put(excerpt);
    /* Overlong and beyond-U+10FFFF forms are replaced; four-byte scalars are kept. */
    excerpt = excerpt_checked("\xc0\x80" "\xf0\x9f\x98\x80" "\xf4\x90\x80\x80", 10);
    assert(!strcmp(f_string(excerpt, "text"), "??\xf0\x9f\x98\x80????")); json_object_put(excerpt);
}
static void diagnose(void) {
    const char *stdout_text = "{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"s\"}\n\xe2\x9a\xa0 Workspace Trust Required\n";
    struct agent_stream stream = {0}; struct f_capture cap = {0}; json_object *record = json_object_new_object(), *diagnostic;
    cap.out = (char *)stdout_text; cap.out_bytes = strlen(stdout_text); cap.err = (char *)"Pass --trust\n"; cap.err_bytes = 13;
    stream.adapter = "cursor-jsonl"; stream.consumed = cap.out_bytes; stream.line_start = (size_t)(strchr(stdout_text, '\n') - stdout_text) + 1; stream.malformed = true;
    agent_diagnose(record, &stream, &cap, 0); assert(!f_field(record, "diagnostic"));
    agent_diagnose(record, &stream, &cap, 125); diagnostic = f_field(record, "diagnostic");
    assert(!strcmp(f_string(f_field(diagnostic, "stdout"), "text"), "\xe2\x9a\xa0 Workspace Trust Required\n"));
    assert(!strcmp(f_string(f_field(diagnostic, "stderr"), "text"), "Pass --trust\n"));
    /* Plain-output adapters keep stdout as their answer, not as a diagnostic. */
    json_object_put(record); record = json_object_new_object(); stream.adapter = "none"; cap.err_bytes = 0;
    agent_diagnose(record, &stream, &cap, 1); assert(!f_field(record, "diagnostic"));
    json_object_put(record);
    /* A lost status observation is kept with its reason even when the run completed. */
    record = json_object_new_object(); stream.observation_failures = 2; stream.observation_exit = 124; stream.observation_timed_out = true;
    stream.observation_error = agent_excerpt("Error: project state lock is busy\n", 34);
    memcpy(stream.pending_status, "idle", 5); memcpy(stream.recorded_status, "running", 8);
    agent_diagnose(record, &stream, &cap, 0); diagnostic = f_field(record, "diagnostic");
    assert(diagnostic && !f_field(diagnostic, "stdout") && !f_field(diagnostic, "stderr"));
    assert(json_object_get_int(f_field(f_field(diagnostic, "observation"), "failures")) == 2);
    assert(json_object_get_int(f_field(f_field(diagnostic, "observation"), "exit_status")) == 124);
    assert(json_object_get_boolean(f_field(f_field(diagnostic, "observation"), "timed_out")));
    assert(!strcmp(f_string(f_field(f_field(diagnostic, "observation"), "stderr"), "text"), "Error: project state lock is busy\n"));
    assert(!strcmp(f_string(f_field(diagnostic, "observation"), "unrecorded_status"), "idle"));
    json_object_put(record); json_object_put(stream.observation_error);
}
#define LONG_LINES 2400
#define LONG_OUT ((size_t)LONG_LINES * 4016U)
#define LONG_ERR ((size_t)LONG_LINES * 4001U)
/* Runs awk, which prints LONG_LINES lines of 4 KB on both streams and then tail, as
 * the provider of stream. Returns the capture. */
static struct f_capture provider_prints(struct agent_stream *stream, const char *adapter, const char *tail) {
    char script[512], *command[] = {(char *)"awk", script, NULL};
    struct f_capture cap; struct f_control control = {0};
    assert(snprintf(script, sizeof(script), "BEGIN { for (i = 0; i < %d; i++) { printf \"{\\\"type\\\":\\\"user\\\"}%%4000s\\n\", \"\"; "
        "printf \"%%4000s\\n\", \"\" > \"/dev/stderr\" }; printf \"%s\" }", LONG_LINES, tail) < (int)sizeof(script));
    stream->adapter = adapter; stream->instance = "instance_a"; stream->events = json_object_new_array();
    control.log_fd[0] = control.log_fd[1] = -1; control.context = stream;
    control.observe = agent_observe; control.release = agent_release;
    assert(!f_run_controlled(command, NULL, 0, 60, &cap, &control));
    return cap;
}
/* Output beyond what one capture holds neither fails the run nor stays in
 * memory: decoded lines go, what is kept is its start, and all is counted. */
static void long_output(void) {
    static const char done[] = "{\\\"type\\\":\\\"result\\\",\\\"is_error\\\":false,\\\"result\\\":\\\"x\\\"}\\n";
    struct agent_stream stream = {0}; struct f_capture cap;
    assert(LONG_OUT > F_LIMIT && LONG_ERR > F_LIMIT);
    f_hydra = "true";
    stream.keep[1] = AGENT_EXCERPT_SOURCE;
    cap = provider_prints(&stream, "claude-jsonl", done);
    assert(!cap.status && !stream.malformed && stream.ended == AGENT_ENDED_WELL && !strcmp(stream.answer, "x"));
    assert(stream.received == stream.consumed && cap.out_bytes <= 2 * AGENT_EVENT_LIMIT && cap.err_bytes == AGENT_EXCERPT_SOURCE);
    assert(cap.out_bytes + stream.dropped[0] == LONG_OUT + 48 && cap.err_bytes + stream.dropped[1] == LONG_ERR);
    released(&stream); f_capture_free(&cap);
    /* A plain answer keeps its start; the count says that it was longer. */
    memset(&stream, 0, sizeof(stream)); stream.keep[0] = AGENT_OUTPUT_LIMIT;
    cap = provider_prints(&stream, "none", "");
    assert(!cap.status && cap.out_bytes == AGENT_OUTPUT_LIMIT && cap.out_bytes + stream.dropped[0] == LONG_OUT);
    released(&stream); f_capture_free(&cap); f_hydra = "hydra";
}
/* A bad line after them is reported by itself; the lines before it are not counted. */
static void long_output_malformed(void) {
    struct agent_stream stream = {0}; struct f_capture cap; json_object *record, *out;
    stream.keep[0] = stream.keep[1] = AGENT_OUTPUT_LIMIT;
    cap = provider_prints(&stream, "claude-jsonl", "not json\\n");
    assert(stream.malformed && cap.out_bytes >= AGENT_OUTPUT_LIMIT && cap.out_bytes < 2 * AGENT_OUTPUT_LIMIT && !strncmp(cap.out, "{\"type\"", 7));
    record = json_object_new_object(); agent_diagnose(record, &stream, &cap, 125); out = f_field(f_field(record, "diagnostic"), "stdout");
    assert(!strcmp(f_string(out, "text"), "not json\n") && json_object_get_int(f_field(out, "bytes")) == 9);
    out = f_field(f_field(record, "diagnostic"), "stderr");
    assert((size_t)json_object_get_int(f_field(out, "bytes")) == LONG_ERR && json_object_get_boolean(f_field(out, "truncated")));
    json_object_put(record); released(&stream); f_capture_free(&cap);
}
/* The user's own contract that cannot be read is not replaced by Hydra's. */
static void unreadable_contract(const char *root) {
    char directory[F_PATH], path[F_PATH]; json_object *profile;
    assert(!f_path(directory, sizeof(directory), root, "profiles/claude") && !f_mkdirs(directory) && !f_path(path, sizeof(path), directory, "adapter.json"));
    assert(!symlink("adapter.json", path) && !agent_profile("claude") && !unlink(path));
    profile = agent_profile("claude"); assert(profile); json_object_put(profile);
}
int main(void) {
    char root[] = "/tmp/hydra-agent-profile-test.XXXXXX", script[F_PATH], link[F_PATH], definition[F_PATH];
    json_object *profile, *input, *args, *values, *evidence, *response; size_t i;
    const char *names[] = {"claude", "codex", "pi", "opencode", "agy", "cursor", NULL};
    const char *bad[] = {
        "{\"input\":\"unknown\"}", "{\"input\":\"prompt\",\"expression\":\"x\"}", "1", "null", NULL
    };
    assert(mkdtemp(root)); f_home = root; f_hydra = "hydra";
    decoders();
    provider_failures();
    how_work_ends(); usage_of_a_run();
    excerpt_bounds(); excerpt_encoding(); diagnose(); long_output(); long_output_malformed();
    retention(root);
    for (i = 0; names[i]; i++) {
        profile = agent_profile(names[i]); assert(profile);
        assert(agent_capability(profile, "usage") == (strcmp(names[i], "cursor") != 0));
        assert(agent_capability(profile, "resume")); assert(!agent_capability(profile, "cost-limit"));
        json_object_put(profile);
    }
    assert(!agent_profile("../escape")); assert(!agent_profile("absent"));
    unreadable_contract(root);
    input = f_parse("{\"schema_version\":1,\"executable\":\"script\",\"argv\":[{\"input\":\"prompt\"}],\"prompt\":\"argument\",\"session\":\"none\",\"adapter\":\"none\",\"probe_argv\":[\"--help\"],\"probe_tokens\":[]}");
    profile = agent_profile_validate(input); assert(profile);
    assert(!agent_capability(profile, "resume")); assert(!agent_capability(profile, "usage"));
    values = f_parse("{\"prompt\":\"a; $(touch /tmp/never) ' \\n b\"}");
    args = agent_arguments(profile, "argv", values); assert(args && json_object_array_length(args) == 2);
    assert(!strcmp(f_text(json_object_array_get_idx(args, 1)), f_string(values, "prompt")));
    json_object_put(args); json_object_put(values); json_object_put(profile);
    for (i = 0; bad[i]; i++) {
        json_object *list = json_object_new_array(); json_object_array_add(list, f_parse_value(bad[i]));
        json_object_object_add(input, "argv", list); assert(!agent_profile_validate(input));
    }
    json_object_object_add(input, "argv", json_object_new_array());
    f_string_add(input, "prompt", "stdin");
    profile = agent_profile_validate(input); assert(profile); json_object_put(profile);
    json_object_object_add(input, "resume_argv", f_parse_value("[\"--last\"]")); assert(!agent_profile_validate(input));
    json_object_object_del(input, "resume_argv");
    assert(!f_path(script, sizeof(script), root, "dispatcher")); assert(!f_path(link, sizeof(link), root, "provider"));
    const char *body = "#!/bin/sh\ncase \"$0\" in */provider) echo provider-1.0;; *) exit 9;; esac\n";
    assert(!f_write(script, body, strlen(body), false)); assert(!chmod(script, 0700)); assert(!symlink(script, link));
    f_string_add(input, "executable", link);
    profile = agent_profile_validate(input); assert(profile);
    evidence = agent_probe(profile); assert(f_string(evidence, "executable_version"));
    assert(!strcmp(f_string(evidence, "executable_version"), "provider-1.0"));
    assert(json_object_get_boolean(f_field(f_field(evidence, "probed"), "invocation_help")));
    assert(!f_field(evidence, "observed")); json_object_put(evidence); json_object_put(profile);
    assert(!f_path(definition, sizeof(definition), root, "definition.json"));
    const char *encoded = json_object_to_json_string_ext(input, JSON_C_TO_STRING_PLAIN);
    assert(!f_write(definition, encoded, strlen(encoded), false));
    char *import[] = {"import", "fixture", definition};
    response = agent_profile_cli(3, import); assert(json_object_get_boolean(f_field(response, "ok"))); json_object_put(response);
    response = agent_profile_cli(3, import); assert(!json_object_get_boolean(f_field(response, "ok"))); json_object_put(response);
    import[1] = "codex";
    response = agent_profile_cli(3, import); assert(!json_object_get_boolean(f_field(response, "ok"))); json_object_put(response);
    profile = agent_profile("fixture"); assert(profile); json_object_put(profile);
    /* A name registered before this builtin existed retains its exact contract. */
    char old_profile[F_PATH], new_profile[F_PATH];
    assert(!f_path(old_profile, sizeof(old_profile), root, "profiles/fixture"));
    assert(!f_path(new_profile, sizeof(new_profile), root, "profiles/agy"));
    assert(!rename(old_profile, new_profile));
    profile = agent_profile("agy"); assert(profile);
    assert(!strcmp(f_string(profile, "executable"), link)); json_object_put(profile);
    assert(!f_path(definition, sizeof(definition), new_profile, "adapter.json"));
    assert(!unlink(definition));
    assert(!f_path(definition, sizeof(definition), new_profile, "executable"));
    assert(!f_write(definition, link, strlen(link), false));
    assert(!agent_profile("agy")); /* A legacy launch script is not this provider. */
    json_object_put(input); f_remove_tree(root);
    puts("Agent profiles: literal argv, transport validation, explicit resume, import isolation, shim-preserving probes and bounded failure diagnostics passed");
    return 0;
}
