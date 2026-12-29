#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/transport/remote.h"
#include "fleet/transport/reply.h"
#include "fleet/transport/server.h"
#include "fleet/transport/bundle.h"
#include "fleet/transport/platform.h"
#include "fleet/cli.h"
#include "fleet/fleet.h"
#include "fleet/task/task.h"
#include "fleet/auth/agent_auth.h"
#include "fleet/discovery/discovery.h"
#include "fleet/enrollment/enrollment.h"
#include "fleet/attention_tui.h"
#include "fleet/review_task.h"
#include "fleet/retention/retention.h"
#include "fleet/revocation/revocation.h"
#include "fleet/placement/placement.h"
#include "tui/fleet_budget.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static json_object *attach_remote(const struct f_remote *remote, json_object *response, const char *project, const char *branch, const char *instance, unsigned seconds) {
    const char *session_id = f_string(f_field(response, "data"), "session_id");
    char *quoted_project = NULL, *quoted_hydra = NULL, *quoted_home = NULL, *quoted_branch = NULL, *quoted_instance = NULL, command[F_PATH * 5 + 128];
    struct f_capture cap = {0};
    if (!session_id || !project || project[0] != '/' || !branch || !instance ||
        !(quoted_project = f_quote(project)) ||
        !(quoted_hydra = f_quote(remote->hydra)) ||
        (remote->home[0] && !(quoted_home = f_quote(remote->home))) ||
        !(quoted_branch = f_quote(branch)) ||
        !(quoted_instance = f_quote(instance))) {
        free(quoted_project); free(quoted_hydra); free(quoted_home); free(quoted_branch); free(quoted_instance);
        return f_error("fleet-attach", "invalid_response", "remote session identity is missing");
    }
    if (snprintf(command, sizeof(command), "cd %s && env LC_ALL=C %s%s %s fleet-local attach %s %s", quoted_project,
                 remote->home[0] ? "HYDRA_HOME=" : "", remote->home[0] ? quoted_home : "",
                 quoted_hydra, quoted_branch, quoted_instance) >= (int)sizeof(command)) {
        free(quoted_project); free(quoted_hydra); free(quoted_home); free(quoted_branch); free(quoted_instance);
        return f_error("fleet-attach", "invalid_response", "remote attachment command is too long");
    }
    free(quoted_project); free(quoted_hydra); free(quoted_home); free(quoted_branch); free(quoted_instance);
    f_ssh(remote, command, NULL, 0, seconds, true, &cap);
    return f_error("fleet-attach", "transport_failed", "cannot execute interactive SSH");
}
static json_object *launch_tui(void) {
    char path[F_PATH]; const char *native = getenv("HYDRA_TUI_BIN"), *bin = getenv("HYDRA_BIN_DIR");
    if (native) execl(native, native, "--fleet", "--hydra", f_hydra, (char *)NULL);
    else if (bin) {
        if (!f_path(path, sizeof(path), bin, "../build/hydra-tui")) execl(path, path, "--fleet", "--hydra", f_hydra, (char *)NULL);
        if (!f_path(path, sizeof(path), bin, "../libexec/hydra/hydra-tui")) execl(path, path, "--fleet", "--hydra", f_hydra, (char *)NULL);
    }
    return f_error("fleet-tui", "missing_dependency", "build or install the optional native TUI");
}
struct fleet_options {
    const char *name, *project, *instance, *output, *input, *digest, *source, *binary, *run, *platform;
    unsigned seconds, jobs, interval;
    int rest;
    bool explicit_timeout, json, ask_now;
};
static json_object *bootstrap_alias(struct f_remote *remote, const struct fleet_options *options) {
    json_object *result;
    if (!options->input || !options->digest) return f_error("fleet-bootstrap", "invalid_input", "input package and sha256 are required");
    result = f_bootstrap(remote, options->input, options->digest, NULL, options->explicit_timeout ? options->seconds : 60);
    if (json_object_get_boolean(f_field(result, "ok")) && f_remote_save(remote)) {
        json_object_put(result); return f_error("fleet-bootstrap", "alias_update_failed", "installed package exists but its alias could not be saved");
    }
    return result;
}
/* An option without a value. */
static bool parse_flag(const char *action, const char *word, struct fleet_options *options) {
    if (!strcmp(word, "--json")) { options->json = true; return true; }
    if (strcmp(word, "--now") || strcmp(action, "tui-visual-data")) return false;
    options->ask_now = true;
    return true;
}
/* Where the text of an option goes; NULL for others. */
static const char **text_option(struct fleet_options *options, const char *word) {
    const struct { const char *name; const char **value; } fields[] = {
        {"--project", &options->project}, {"--instance", &options->instance}, {"--output", &options->output},
        {"--input", &options->input}, {"--sha256", &options->digest}, {"--source", &options->source},
        {"--binary", &options->binary}, {"--run", &options->run}, {"--platform", &options->platform}};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) if (!strcmp(word, fields[i].name)) return fields[i].value;
    return NULL;
}
/* Where the number of an option goes; NULL for others. */
static unsigned *number_option(struct fleet_options *options, const char *word) {
    if (!strcmp(word, "--jobs")) return &options->jobs;
    if (!strcmp(word, "--interval")) return &options->interval;
    return strcmp(word, "--timeout") ? NULL : &options->seconds;
}
static json_object *parse_options(int argc, char **argv, struct fleet_options *options) {
    int i;
    for (i = 1; i < argc; i++) {
        const char **text; unsigned *number; unsigned long value; char *end;
        if (!strcmp(argv[i], "--")) { options->rest = i + 1; break; }
        if (parse_flag(argv[0], argv[i], options)) continue;
        if (argv[i][0] != '-' && !options->name) { options->name = argv[i]; continue; }
        if (i + 1 >= argc) return f_error("fleet", "invalid_input", "missing option value");
        if ((text = text_option(options, argv[i]))) { *text = argv[++i]; continue; }
        if (!(number = number_option(options, argv[i]))) return f_error("fleet", "invalid_input", "unknown option");
        value = strtoul(argv[++i], &end, 10);
        if (!*argv[i] || *end || !value || value > (number == &options->jobs ? 16UL : 300UL)) return f_error("fleet", "invalid_input", "jobs must be 1-16; timeout and interval must be 1-300 seconds");
        *number = (unsigned)value;
        if (number == &options->seconds) options->explicit_timeout = true;
    }
    return NULL;
}
/* fleet package --source ROOT --binary FILE --output NEW [--platform OS-ARCH] */
static json_object *package_action(const struct fleet_options *options) {
    struct f_platform platform; json_object *result, *data; char hash[65]; const char *text;
    if (!options->source || !options->binary || !options->output) return f_error("fleet-package", "invalid_input", "source, target binary, and output are required");
    if (options->platform && f_platform_parse(&platform, options->platform))
        return f_error("fleet-package", "invalid_input", "--platform must be linux or darwin with x86_64 or aarch64, e.g. linux-x86_64");
    result = f_package_installation(options->source, options->binary, options->platform ? &platform : NULL);
    if (!json_object_get_boolean(f_field(result, "ok"))) return result;
    text = json_object_to_json_string_ext(f_field(result, "data"), JSON_C_TO_STRING_PLAIN);
    if (f_write(options->output, text, strlen(text), false) || f_hash(options->output, hash)) { json_object_put(result); return f_error("fleet-package", "io_failed", "cannot write new package output"); }
    json_object_put(result);
    data = json_object_new_object(); f_string_add(data, "file", options->output); f_string_add(data, "sha256", hash);
    if (options->platform) f_string_add(data, "platform", options->platform);
    return f_success("fleet-package", data);
}
/* Takes over the overview. */
static json_object *attention_of(json_object *overview) {
    json_object *result = json_object_get_boolean(f_field(overview, "ok")) ? f_attention_aggregate(overview) : overview;
    if (result != overview) json_object_put(overview);
    return result;
}
static json_object *aggregate_action(const char *action, const struct fleet_options *options) {
    if (!strcmp(action, "overview")) return f_observation_aggregate(options->seconds, options->jobs);
    if (!strcmp(action, "attention")) {
        return attention_of(f_observation_aggregate(options->seconds, options->jobs));
    }
    if (!strcmp(action, "list") || !strcmp(action, "doctor")) return f_aggregate(action, options->seconds, options->jobs);
    return NULL;
}
json_object *f_attention_remote(void) { return attention_of(f_observation_control(HYDRA_FLEET_TUI_REQUEST_SECONDS, false, NULL)); }
static json_object *attention_data_action(void)
{
    json_object *attention = f_attention_remote(); struct f_attention all = {0}; bool shown;
    if (!json_object_get_boolean(f_field(attention, "ok"))) return attention;
    shown = f_attention_add(&all, attention) && f_attention_print(&all);
    hydra_text_free(&all.rows); json_object_put(attention);
    return shown ? NULL : f_error("fleet-attention", "projection_failed", "attention snapshot could not be encoded for the native TUI");
}

/* A handled command may return NULL after writing its raw output. */
static bool domain_cli(int argc, char **argv, json_object **result) {
    if (!strcmp(argv[0], "review") || !strcmp(argv[0], "review-data")) *result = review_task_cli(argc - 1, argv + 1, !strcmp(argv[0], "review-data"));
    else if (!strcmp(argv[0], "discover") || !strcmp(argv[0], "qualify")) *result = hd_cli(argc, argv);
    else if (!strcmp(argv[0], "enroll")) *result = enrollment_cli(argc - 1, argv + 1);
    else if (!strcmp(argv[0], "auth")) *result = auth_cli(argc - 1, argv + 1);
    else if (!strcmp(argv[0], "task")) *result = task_cli(argc - 1, argv + 1);
    else if (!strcmp(argv[0], "retention")) *result = retention_cli(argc - 1, argv + 1);
    else if (!strcmp(argv[0], "revoke")) *result = revocation_cli(argc - 1, argv + 1);
    else if (!strcmp(argv[0], "placement")) *result = placement_cli(argc - 1, argv + 1);
    else return false;
    return true;
}
/* Revoked bindings block every new remote operation before any transport. */
static json_object *revoked_operation(const struct fleet_options *options) {
    if (options->name && revocation_blocked("transport", options->name)) return revocation_error("fleet", "transport", options->name);
    if (options->project && revocation_blocked("project", options->project)) return revocation_error("fleet", "project", options->project);
    if (options->digest && revocation_blocked("package", options->digest)) return revocation_error("fleet", "package", options->digest);
    return NULL;
}
/* Text from another host must not drive this terminal: C0, DEL and the C1
 * controls, which UTF-8 writes as C2 80 to C2 9F, are printed as '?'. */
static void print_remote_text(const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    for (; p && *p; p++) {
        bool c1 = *p == 0xc2 && p[1] >= 0x80 && p[1] <= 0x9f;
        putchar(c1 || (*p < 32 && *p != '\n' && *p != '\t') || *p == 127 ? '?' : *p);
        if (c1) p++;
    }
    putchar('\n');
}
/* `fleet tail` prints the text itself unless --json asked for the envelope. */
static json_object *tail_result(const char *action, const struct fleet_options *options, json_object *result) {
    if (strcmp(action, "tail") || options->json) return result;
    print_remote_text(f_string(f_field(result, "data"), "text"));
    json_object_put(result); return NULL;
}
static bool only_reads(const char *action, const struct f_reply *reply) {
    static const char *const observations[] = {"list", "doctor", "admission", "tail", NULL};
    return !strcmp(action, "reply") ? !reply->answers : f_listed(observations, action);
}
static json_object *command_arguments(int argc, char **argv, int first) {
    json_object *args = json_object_new_array();
    for (; first < argc; first++) json_object_array_add(args, json_object_new_string(argv[first]));
    return args;
}
static json_object *usage_action(void) {
    json_object *data = json_object_new_object();
    f_string_add(data, "usage", "fleet discover|qualify --ssh ALIAS ... [--inventory FILE --select NAME ...] [--source ssh-config[:FILE]|ansible-inventory:FILE|dns-sd[:DOMAIN] ... [--select NAME ...] [--diff]] [--ssh-config FILE] [--timeout 1-30]; fleet enroll review --input QUALIFICATION --candidate ID [--candidate ID...] --output INTENT --project /absolute [--package FILE --sha256 HASH --prefix /path]; fleet enroll apply --input INTENT --confirm DIGEST; fleet enroll status --input INTENT; fleet revoke candidate|source|transport|package|project ID --reason TEXT; fleet revoke list [--scope SCOPE]; fleet list|overview|attention|doctor|reconcile|watch [--timeout N --jobs N]; fleet package --source ROOT --binary FILE --output NEW [--platform OS-ARCH]; fleet bootstrap HOST --input PACKAGE --sha256 HASH; fleet send HOST --project /path [--instance ID] -- BRANCH MESSAGE; fleet tail HOST --project /path [--instance ID] [--json] -- BRANCH [LINES]; fleet reply HOST --project /path -- BRANCH [--wait ID --allow|--deny [-- WHY]|--answer ANSWER...|-- TEXT]; fleet init|spawn|signal|cancel|workflow|attach|export|import HOST --project /path -- ARGS; fleet placement explain|replay|withdraw TASK_ID; fleet placement drain|undrain HOST; fleet placement policy");
    return f_success("fleet-help", data);
}
static void watch_hosts(const struct fleet_options *options) {
    while (!f_stopped) {
        struct timespec pause = {0, 100000000}; unsigned tick; json_object *result = f_aggregate("list", options->seconds, options->jobs);
        (void)f_emit(result); json_object_put(result); fflush(stdout);
        for (tick = 0; tick < options->interval * 10 && !f_stopped; tick++) nanosleep(&pause, NULL);
    }
}
/* The actions that ask no single host. *result may be NULL after raw output. */
static bool own_action(const char *action, const struct fleet_options *options, json_object **result) {
    *result = NULL;
    if (!strcmp(action, "handshake") && !options->name) *result = f_handshake();
    else if (!strcmp(action, "tui")) *result = launch_tui();
    else if (!strcmp(action, "tui-visual-data")) (void)f_tui_data(HYDRA_FLEET_TUI_REQUEST_SECONDS, options->ask_now);
    else if (!strcmp(action, "attention-data")) *result = attention_data_action();
    else if (!strcmp(action, "package")) *result = package_action(options);
    else if (!strcmp(action, "watch")) watch_hosts(options);
    else return !options->name && (*result = aggregate_action(action, options)) != NULL;
    return true;
}
static json_object *not_advertised(void) { return f_error("fleet", "capability_unavailable", "remote does not advertise this operation"); }
/* Sends an action that only reads: it travels in the SSH session of the
 * handshake and is judged after it. */
static json_object *ask_remote(struct f_remote *remote, json_object *request, const char *action, unsigned handshake_seconds, unsigned seconds) {
    json_object *handshake = NULL, *result = f_request_observed(remote, request, handshake_seconds, seconds, &handshake);
    handshake = f_handshake_judged(remote, handshake);
    if (!json_object_get_boolean(f_field(handshake, "ok"))) { json_object_put(result); return handshake; }
    if (!f_advertises(handshake, action)) { json_object_put(result); result = not_advertised(); }
    json_object_put(handshake);
    return result;
}
/* Why a host does not take an action that changes something, or NULL. Such an
 * action is sent only to a receiver whose handshake has been judged. */
static json_object *refused_action(struct f_remote *remote, const char *action, unsigned seconds) {
    json_object *handshake = f_observe(remote, "handshake", seconds); bool advertised;
    if (!json_object_get_boolean(f_field(handshake, "ok"))) return handshake;
    advertised = f_advertises(handshake, action);
    json_object_put(handshake);
    return advertised ? NULL : not_advertised();
}
/* When the answer was lost, nobody knows what the action did. */
static json_object *act_on_remote(struct f_remote *remote, json_object *request, unsigned seconds) {
    static const char *const lost[] = {"timeout", "offline", "cancelled", NULL};
    json_object *result = f_request(remote, request, seconds); const char *code = f_string(f_field(result, "error"), "code");
    if (!json_object_get_boolean(f_field(result, "ok")) && code && f_listed(lost, code)) f_string_add(f_field(result, "error"), "code", "outcome_unknown");
    return result;
}
/* The request of an action; NULL when the bundle to import cannot be read. */
static json_object *action_request(const char *action, const struct fleet_options *options, json_object *args) {
    json_object *request = json_object_new_object(), *bundle; char *text;
    json_object_object_add(request, "protocol", json_object_new_int(F_PROTOCOL)); f_string_add(request, "action", action);
    if (options->project) f_string_add(request, "project", options->project);
    if (options->instance) f_string_add(request, "instance", options->instance);
    if (options->run) f_string_add(request, "run", options->run);
    json_object_object_add(request, "args", args);
    if (strcmp(action, "import")) return request;
    text = options->input ? f_read(options->input, F_LIMIT) : NULL; bundle = text ? f_parse(text) : NULL; free(text);
    if (!bundle) { json_object_put(request); return NULL; }
    json_object_object_add(request, "bundle", bundle);
    return request;
}
/* What is left to do here with the answer of a host. Takes it over. */
static json_object *receive_answer(const char *action, const struct fleet_options *options, const struct f_remote *remote, const char *branch, json_object *result) {
    const char *text; json_object *failure;
    if (!json_object_get_boolean(f_field(result, "ok"))) return result;
    if (!strcmp(action, "export")) {
        text = json_object_to_json_string_ext(f_field(result, "data"), JSON_C_TO_STRING_PLAIN);
        if (!options->output || f_write(options->output, text, strlen(text), false)) { json_object_put(result); return f_error("fleet-export", "io_failed", "a new output path is required"); }
    }
    if (strcmp(action, "attach")) return tail_result(action, options, result);
    failure = attach_remote(remote, result, options->project, branch, options->instance, options->seconds);
    json_object_put(result);
    return failure;
}
json_object *f_cli(int argc, char **argv) {
    const char *action;
    struct fleet_options options = {.seconds = 5, .jobs = 4, .interval = 5, .rest = argc};
    json_object *result, *request, *args; struct f_remote remote; struct f_reply reply; bool observation; unsigned seconds;
    if (argc < 1) return f_error("fleet", "invalid_input", "use hydra fleet help");
    action = argv[0];
    if (domain_cli(argc, argv, &result)) return result;
    if (!strcmp(action, "help") || !strcmp(action, "--help")) return usage_action();
    if ((result = parse_options(argc, argv, &options)) || (result = revoked_operation(&options))) return result;
    if (!strcmp(action, "reconcile")) action = "list";
    if (own_action(action, &options, &result)) return result;
    if (!options.name || f_remote_load(options.name, &remote)) return f_error("fleet", "invalid_alias", "register a remote with hydra remote add");
    if (!strcmp(action, "bootstrap")) return bootstrap_alias(&remote, &options);
    /* The handshake is the receiver's capability list, so no capability gates
     * it: its answer, judged, is the result (offline, remote_failed and
     * version_mismatch stay distinct). */
    if (!strcmp(action, "handshake")) return f_observe(&remote, "handshake", options.seconds);
    args = command_arguments(argc, argv, options.rest); reply = f_reply_read(args);
    if (!strcmp(action, "reply") && !reply.valid) { json_object_put(args); return f_error("fleet", "invalid_input", F_REPLY_USAGE); }
    observation = only_reads(action, &reply);
    seconds = options.explicit_timeout ? options.seconds : (observation && strcmp(action, "admission") ? 5 : 300);
    if (!observation && (result = refused_action(&remote, action, options.seconds))) { json_object_put(args); return result; }
    if (!(request = action_request(action, &options, args))) return f_error("fleet-import", "invalid_input", "a valid input bundle is required");
    result = observation ? ask_remote(&remote, request, action, options.seconds, seconds) : act_on_remote(&remote, request, seconds);
    json_object_put(request);
    return receive_answer(action, &options, &remote, options.rest < argc ? argv[options.rest] : NULL, result);
}
