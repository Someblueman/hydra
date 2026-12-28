#include "fleet/commands/commands.h"

/* hydra remote and hydra fleet. */
#define JSON OPTION("--json", "Versioned JSON output")
#define TIMEOUT OPTION_TAKES("--timeout", "seconds", NULL, "SSH connect timeout, 1-300 seconds")
#define APPROVE OPTION_TAKES("--approve", "sha256", NULL, "Exact plan_sha256")
#define BINARY OPTION_TAKES("--binary", "file", "@files", "Fleet helper built for the remote platform")
#define AGENT OPTION_TAKES("--agent", "agent", "claude codex opencode cursor agy pi", "Agent")

static const struct command_option setup_options[] = {
    OPTION_TAKES("--ssh-config", "file", "@files", "Trusted OpenSSH config"), BINARY,
    OPTION_TAKES("--project", "directory", "@directories", "Local repository to put on the host"), APPROVE, TIMEOUT, JSON, OPTIONS_END};
static const struct command_option trust_key_options[] = {
    OPTION_TAKES("--fingerprint", "fingerprint", NULL, "Approve exactly this SHA256 host key"), TIMEOUT, JSON, OPTIONS_END};
static const struct command_option preflight_options[] = {TIMEOUT, JSON, OPTIONS_END};
static const struct command_option provision_options[] = {APPROVE, BINARY, TIMEOUT, JSON, OPTIONS_END};
static const struct command_option agents_options[] = {OPTION_MANY("--record", "executable=path", NULL, "Where an agent lives on the host"), TIMEOUT, JSON, OPTIONS_END};
static const struct command_option install_options[] = {AGENT, APPROVE, TIMEOUT, JSON, OPTIONS_END};
static const struct command_option sign_in_options[] = {AGENT, TIMEOUT, JSON, OPTIONS_END};
static const struct command_option project_options[] = {
    OPTION_TAKES("--from", "directory", "@directories", "Local repository"), OPTION_TAKES("--to", "path", NULL, "Absolute path on the host"), APPROVE,
    OPTION("--skip", "Leave the host without the waiting project"), TIMEOUT, JSON, OPTIONS_END};
const struct command_entry remote_commands[] = {
    {.name = "setup", .first = "status list remove", .options = setup_options}, {.name = "trust-key", .options = trust_key_options},
    {.name = "preflight", .options = preflight_options}, {.name = "provision", .options = provision_options}, {.name = "agents", .options = agents_options},
    {.name = "install-agent", .options = install_options}, {.name = "sign-in", .options = sign_in_options}, {.name = "project", .options = project_options},
    {.name = NULL}};

#define SCAN_OPTIONS \
    OPTION_MANY("--ssh", "alias", NULL, "Select an OpenSSH alias"), OPTION_TAKES("--inventory", "file", "@files", "Static JSON inventory"), \
    OPTION_MANY("--select", "name", NULL, "Select an inventory or source record"), \
    OPTION_MANY("--source", "source", "ssh-config ansible-inventory: dns-sd", "Live source: ssh-config[:FILE], ansible-inventory:FILE, dns-sd[:DOMAIN]"), \
    OPTION("--diff", "List added, removed and changed records against the previous snapshot"), \
    OPTION_TAKES("--ssh-config", "file", "@files", "Trusted OpenSSH config"), OPTION_TAKES("--timeout", "seconds", NULL, "Per-process deadline, 1-30 seconds"), JSON
static const struct command_option discover_options[] = {SCAN_OPTIONS, OPTIONS_END};
static const struct command_option qualify_options[] = {
    SCAN_OPTIONS, OPTION_TAKES("--require", "capability", NULL, "Advertised capability"),
    OPTION_TAKES("--progress", "file", "@files", "Absolute progress export"), OPTIONS_END};
static const struct command_option enroll_options[] = {
    OPTION_TAKES("--input", "file", "@files", "Qualification result or reviewed intent"), OPTION_TAKES("--output", "file", "@files", "New intent file"),
    OPTION_MANY("--candidate", "id", NULL, "Candidate ID"), OPTION_TAKES("--project", "path", NULL, "Absolute remote project"),
    OPTION_TAKES("--package", "file", "@files", "Pinned package"), OPTION_TAKES("--sha256", "sha256", NULL, "Package digest"),
    OPTION_TAKES("--prefix", "path", NULL, "Exact install prefix"), OPTION_TAKES("--alias", "alias", NULL, "Alias for one candidate"),
    OPTION_TAKES("--confirm", "sha256", NULL, "Intent digest"), OPTION_TAKES("--timeout", "seconds", NULL, "Transport deadline"), JSON, OPTIONS_END};
static const struct command_option revoke_options[] = {
    OPTION_TAKES("--reason", "text", NULL, "Retained reason, required"),
    OPTION_TAKES("--scope", "scope", "candidate source transport package project", "Filter list by scope"), JSON, OPTIONS_END};
static const struct command_option auth_options[] = {
    AGENT, OPTION_TAKES("--provider", "provider", NULL, "Credential provider"), OPTION_TAKES("--source", "file", "@files", "Private credential file"),
    OPTION_TAKES("--approve", "sha256", NULL, "Exact preview hash"), OPTION_TAKES("--executable", "path", NULL, "Remote login executable"), OPTIONS_END};
static const struct command_option placement_options[] = {OPTION_TAKES("--timeout", "seconds", NULL, "Withdrawal transport deadline"), JSON, OPTIONS_END};

#define TASK_ID OPTION_TAKES("--id", "task", NULL, "Accepted task ID")
#define TASK_INPUT OPTION_TAKES("--input", "file", "@files", "Prepared package")
#define TRUST OPTION_TAKES("--trust-spec", "sha256", NULL, "Authorize exact task digest")
#define DEADLINE OPTION_TAKES("--timeout", "seconds", NULL, "Transport deadline")
static const struct command_option prepare_options[] = {
    OPTION_TAKES("--source", "directory", "@directories", "Repository"), OPTION_TAKES("--spec", "file", "@files", "Task specification"),
    OPTION_TAKES("--output", "file", "@files", "New package file"), OPTIONS_END};
static const struct command_option package_options[] = {TASK_INPUT, OPTIONS_END};
static const struct command_option submit_options[] = {
    TASK_INPUT, OPTION_TAKES("--key", "key", NULL, "Stable submission key"), TRUST,
    OPTION_TAKES("--placement", "host", "auto", "Automatic or pinned host placement"),
    OPTION_MANY("--separate-from", "task", NULL, "Keep away from this task's host"), OPTIONS_END};
static const struct command_option start_options[] = {TASK_ID, TRUST, OPTIONS_END};
static const struct command_option task_options[] = {TASK_ID, OPTIONS_END};
static const struct command_option withdraw_options[] = {TASK_ID, DEADLINE, OPTIONS_END};
static const struct command_option decide_options[] = {
    TASK_ID, TRUST, OPTION_TAKES("--request", "request", NULL, "Approval request ID"), OPTION_TAKES("--decision", "decision", "approve reject", "Decision"),
    OPTION_TAKES("--by", "label", NULL, "Who decides"), OPTIONS_END};
static const struct command_option collect_options[] = {TASK_ID, TASK_INPUT, OPTION_TAKES("--into", "directory", "@directories", "Collection repository"), DEADLINE, OPTIONS_END};
static const struct command_option collected_options[] = {
    TASK_ID, OPTION_TAKES("--into", "directory", "@directories", "Collection repository"), OPTION_TAKES("--format", "format", "candidates", "Collection output"), OPTIONS_END};
static const struct command_option result_options[] = {TASK_ID, OPTION_TAKES("--output", "file", "@files", "New result file"), DEADLINE, OPTIONS_END};
static const struct command_option logs_options[] = {
    TASK_ID, OPTION_TAKES("--source", "source", "owner work", "Whose log"), OPTION_TAKES("--stream", "stream", "stdout stderr", "Log stream"),
    OPTION_TAKES("--offset", "bytes", NULL, "Byte offset"), OPTION_TAKES("--limit", "bytes", NULL, "Page bytes"),
    OPTION_TAKES("--step", "step", NULL, "Workflow log step"), OPTION_TAKES("--attempt", "attempt", NULL, "Workflow attempt"), OPTIONS_END};
static const struct command_entry task_commands[] = {
    {.name = "prepare", .options = prepare_options}, {.name = "inspect", .options = package_options}, {.name = "announce", .options = package_options},
    {.name = "submit", .options = submit_options}, {.name = "start", .options = start_options}, {.name = "resume", .options = start_options},
    {.name = "requests"}, {.name = "decide", .options = decide_options}, {.name = "status"}, {.name = "observe"},
    {.name = "cancel", .options = withdraw_options}, {.name = "withdraw", .options = withdraw_options}, {.name = "logs", .options = logs_options},
    {.name = "result", .options = result_options}, {.name = "inspect-result", .options = package_options}, {.name = "collect", .options = collect_options},
    {.name = "collected", .options = collected_options}, {.name = NULL}};

static const struct command_option fleet_options[] = {
    JSON, OPTION_TAKES("--jobs", "1-16", NULL, "Hosts asked at once"), TIMEOUT, OPTIONS_END};
static const struct command_option on_host_options[] = {
    OPTION_TAKES("--project", "path", NULL, "Absolute project on the host"), OPTION_TAKES("--instance", "id", NULL, "Exact instance of the head"), JSON, TIMEOUT, OPTIONS_END};
static const struct command_option bootstrap_options[] = {
    OPTION_TAKES("--input", "file", "@files", "Package"), OPTION_TAKES("--sha256", "sha256", NULL, "Package digest"), JSON, TIMEOUT, OPTIONS_END};
static const struct command_option pack_options[] = {
    OPTION_TAKES("--source", "directory", "@directories", "Hydra checkout"), BINARY, OPTION_TAKES("--output", "file", "@files", "New package"),
    OPTION_TAKES("--platform", "os-arch", NULL, "Platform of the helper"), JSON, OPTIONS_END};
#define ON_HOST(word) {.name = word, .options = on_host_options}
#define ACROSS(word) {.name = word, .options = fleet_options}
const struct command_entry fleet_commands[] = {
    {.name = "discover", .options = discover_options}, {.name = "qualify", .options = qualify_options},
    {.name = "enroll", .first = "review apply status", .options = enroll_options},
    {.name = "revoke", .first = "candidate source transport package project list", .options = revoke_options},
    {.name = "auth", .first = "status preview copy login help", .options = auth_options},
    {.name = "placement", .first = "explain replay withdraw drain undrain policy help", .options = placement_options},
    {.name = "task", .first = "prepare inspect announce submit start resume requests decide status observe cancel withdraw logs result inspect-result collect collected help",
     .options = task_options, .commands = task_commands},
    {.name = "bootstrap", .options = bootstrap_options}, {.name = "package", .options = pack_options},
    ACROSS("list"), ACROSS("overview"), ACROSS("doctor"), ACROSS("reconcile"), ACROSS("watch"),
    ON_HOST("handshake"), ON_HOST("admission"), ON_HOST("init"), ON_HOST("spawn"), ON_HOST("signal"), ON_HOST("cancel"), ON_HOST("send"), ON_HOST("tail"),
    ON_HOST("reply"), ON_HOST("workflow"), ON_HOST("attach"), ON_HOST("export"), ON_HOST("import"), {.name = NULL}};
