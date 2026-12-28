#include "fleet/commands/commands.h"

/* What puts work together: workflows, plans, epics, goals, pools, schedules
 * and wakes. */
#define AGENTS "claude codex cursor agy opencode pi copilot aider gemini"
#define JSON OPTION("--json", "Output versioned JSON")
#define BRANCH OPTION_TAKES("--branch", "head", "@heads", "Head that proposes")
#define ASSET OPTION_MANY("--asset", "NAME=FILE", NULL, "Publish an asset with the proposal")
#define EVERY OPTION_TAKES("--every", "interval", NULL, "How often: Nm, Nh or Nd")
#define INSTALL OPTION("--install", "Install the host timer too")

static const struct command_option json_only[] = {JSON, OPTIONS_END};

#define ASSETS OPTION_TAKES("--assets-dir", "directory", "@directories", "Directory holding the plan assets")
#define ESTIMATES OPTION_TAKES("--estimates", "file", "@files", "What the steps are expected to take")
static const struct command_option wp_propose_options[] = {OPTION_TAKES("--branch", "head", "@heads", "Head that owns the proposal"), ASSET, OPTIONS_END};
static const struct command_option wp_proposal_options[] = {
    OPTION("--local-policy", "Write the local policy preset"), OPTION_TAKES("--return", "feedback", NULL, "Return the proposal with requested changes"), OPTIONS_END};
static const struct command_option wp_validate_options[] = {ASSETS, OPTIONS_END};
static const struct command_option wp_compile_options[] = {OPTION_TAKES("--head", "head", "@heads", "Head whose plan this is"), ASSETS, OPTIONS_END};
static const struct command_option wp_estimate_options[] = {ESTIMATES, OPTIONS_END};
static const struct command_option wp_decision_options[] = {
    OPTION_TAKES("--select", "compiled.json", "@files", "The plan that is taken; its reason follows"),
    OPTION_MANY("--reject", "compiled.json", "@files", "A plan that is not; its reason follows"), ESTIMATES, JSON, OPTIONS_END};
static const struct command_option wp_expand_options[] = {
    OPTION_TAKES("--run", "run", NULL, "Base run to expand"), OPTION_TAKES("--proposal", "file", "@files", "Expansion proposal"), JSON, OPTIONS_END};
static const struct command_option wp_run_options[] = {OPTION_TAKES("--accept", "sha256", NULL, "Accept exact compiled digest"), OPTIONS_END};
static const struct command_entry workflow_plan_commands[] = {
    {.name = "propose", .first = "@files", .options = wp_propose_options}, {.name = "proposal", .first = "@heads", .options = wp_proposal_options},
    {.name = "validate", .first = "@files", .rest = "@files", .options = wp_validate_options}, {.name = "compile", .first = "@files", .rest = "@files", .options = wp_compile_options},
    {.name = "show", .first = "@files", .options = json_only}, {.name = "obligations", .first = "@files", .options = json_only},
    {.name = "explain", .first = "@files", .options = wp_estimate_options}, {.name = "compare", .first = "@files", .rest = "@files", .options = wp_estimate_options},
    {.name = "evaluate", .first = "@files", .rest = "@files", .options = wp_estimate_options},
    {.name = "decision", .first = "record list show", .rest = "@heads", .options = wp_decision_options},
    {.name = "expand", .first = "@heads", .options = wp_expand_options}, {.name = "run", .first = "@files", .options = wp_run_options}, {.name = NULL}};
static const struct command_option workflow_decide_options[] = {OPTION_TAKES("--by", "label", NULL, "Who decides"), OPTIONS_END};
static const struct command_option workflow_compare_options[] = {OPTION_TAKES("--format", "format", "json text", "Output format"), OPTIONS_END};
const struct command_entry workflow_commands[] = {
    {.name = "plan", .first = "schema propose proposal validate compile show obligations checks explain compare evaluate observed decision expand run result", .commands = workflow_plan_commands},
    {.name = "show", .first = "@files"}, {.name = "validate", .first = "@files"}, {.name = "dry-run", .first = "@files"}, {.name = "run", .first = "@files"},
    {.name = "status", .options = json_only}, {.name = "requests", .options = json_only}, {.name = "decide", .options = workflow_decide_options},
    {.name = "statistics-compare", .first = "@files", .rest = "@files", .options = workflow_compare_options}, {.name = NULL}};

static const struct command_option plan_show_options[] = {OPTION("--technical", "Technical view"), JSON, OPTIONS_END};
static const struct command_option plan_approve_options[] = {
    OPTION_TAKES("--accept", "sha256", NULL, "Digest to approve"), OPTION("--allow-agent-environment", "Approve from an agent session"), OPTIONS_END};
static const struct command_option plan_decide_options[] = {OPTION_TAKES("--step", "step", NULL, "Step whose question to answer"), OPTIONS_END};
static const struct command_option plan_policy_options[] = {
    OPTION_TAKES("--allow-tool", "tool", NULL, "Allow a tool"), OPTION_TAKES("--remove-tool", "tool", NULL, "Remove a tool"),
    OPTION_TAKES("--steps", "count", NULL, "Steps at a time"), OPTION_TAKES("--minutes", "minutes", NULL, "Minutes per plan"),
    OPTION_TAKES("--heads", "count", NULL, "Heads per plan"), OPTION_TAKES("--review", "profile", AGENTS " off", "Profile that reviews every plan, or off"),
    OPTION_TAKES("--rounds", "count", NULL, "How often rejected work goes back to its author"),
    OPTION_TAKES("--protect", "path", "@files", "Ask before a change to a path lands"), OPTION_TAKES("--unprotect", "path", "@files", "Stop asking about a path"),
    OPTION_TAKES("--push", "branch", "@branches off", "Branches that plans may push to, or off"), OPTION("--reset", "Restore the default policy"), JSON, OPTIONS_END};
static const struct command_option plan_propose_options[] = {BRANCH, ASSET, OPTIONS_END};
const struct command_entry plan_commands[] = {
    {.name = "show", .first = "@heads", .options = plan_show_options}, {.name = "approve", .first = "@heads", .options = plan_approve_options},
    {.name = "decide", .first = "approve reject", .options = plan_decide_options}, {.name = "review", .options = json_only}, {.name = "hosts", .options = json_only},
    {.name = "policy", .options = plan_policy_options}, {.name = "propose", .first = "@files", .options = plan_propose_options}, {.name = NULL}};

#define EPIC OPTION_TAKES("--epic", "epic", NULL, "Epic of the part")
static const struct command_option epic_new_options[] = {OPTION_TAKES("--profile", "profile", AGENTS, "Agent that divides the goal"), BRANCH, OPTIONS_END};
static const struct command_option epic_approve_options[] = {
    OPTION_TAKES("--accept", "sha256", NULL, "Digest to approve"), OPTION_TAKES("--parallel", "count", "1 2 3 4 5 6 7 8", "Parts at a time"),
    OPTION_TAKES("--retries", "count", "0 1 2 3", "Tries again for a failed part"), OPTION_TAKES("--plans", "count", NULL, "Plans that may start without you"), OPTIONS_END};
static const struct command_option epic_part_options[] = {EPIC, OPTIONS_END};
static const struct command_option epic_steer_options[] = {
    OPTION_TAKES("--on-course", "text", NULL, "The epic is on course"), OPTION_TAKES("--off-course", "text", NULL, "It is not, and why"), EPIC, OPTIONS_END};
static const struct command_option epic_land_options[] = {OPTION("--so-far", "Land the parts that are done"), OPTION("--keep-head", "Keep the epic head"), OPTIONS_END};
static const struct command_option epic_propose_options[] = {BRANCH, OPTIONS_END};
const struct command_entry epic_commands[] = {
    {.name = "new", .options = epic_new_options}, {.name = "approve", .options = epic_approve_options}, {.name = "status", .options = json_only},
    {.name = "retry", .options = epic_part_options}, {.name = "replan", .options = epic_part_options}, {.name = "done", .options = epic_part_options},
    {.name = "decide", .options = epic_part_options}, {.name = "steer", .options = epic_steer_options}, {.name = "land", .options = epic_land_options},
    {.name = "propose", .first = "@files", .options = epic_propose_options}, {.name = NULL}};

static const struct command_option goal_add_options[] = {EVERY, INSTALL, OPTION_TAKES("--profile", "profile", AGENTS, "Agent that starts when it fails"), OPTIONS_END};
const struct command_entry goal_commands[] = {
    {.name = "add", .rest = "@files", .options = goal_add_options}, {.name = "status", .options = json_only}, {.name = "list", .options = json_only}, {.name = NULL}};

#define LEASE OPTION_TAKES("--lease", "seconds", NULL, "Claim lease")
#define RETRY OPTION_TAKES("--retry", "count", NULL, "Retries for idempotent tasks")
#define WORKER OPTION_TAKES("--worker", "label", NULL, "Worker label")
#define WORKFLOW OPTION_TAKES("--workflow", "id|path", "@files", "Workflow ID or path")
static const struct command_option pool_create_options[] = {
    OPTION_TAKES("--max-tasks", "count", NULL, "Sealed task bound"), OPTION_TAKES("--max-outstanding", "count", NULL, "Claimed tasks at once"),
    OPTION_TAKES("--max-expansions", "count", NULL, "Sealed expansion bound"), OPTION_TAKES("--max-artifact-bytes", "bytes", NULL, "Task definition byte bound"),
    OPTION_TAKES("--max-repair-rounds", "count", NULL, "Operator retry bound"), LEASE, RETRY, JSON, OPTIONS_END};
static const struct command_option pool_add_options[] = {
    WORKFLOW, OPTION_TAKES("--exec", "head", "@heads", "Head that runs the argv"), OPTION_TAKES("--id", "task", NULL, "Task ID"),
    OPTION("--idempotent", "Task may retry"), RETRY, OPTION("--seal", "Seal the expansion after adding"), JSON, OPTIONS_END};
static const struct command_option pool_claim_options[] = {WORKER, OPTION_TAKES("--owner-pid", "pid", NULL, "Worker process ID"), LEASE, JSON, OPTIONS_END};
static const struct command_option pool_complete_options[] = {
    OPTION_TAKES("--token", "token", NULL, "Claim token"), OPTION_TAKES("--by", "label", NULL, "Operator label"),
    OPTION_TAKES("--outcome", "outcome", "succeeded failed retry", "Reported outcome"), OPTION_TAKES("--run", "run", NULL, "Workflow run ID"), JSON, OPTIONS_END};
static const struct command_option pool_run_options[] = {WORKER, OPTION_TAKES("--max", "count", NULL, "Tasks to execute"), LEASE, JSON, OPTIONS_END};
const struct command_entry pool_commands[] = {
    {.name = "create", .options = pool_create_options}, {.name = "add", .options = pool_add_options}, {.name = "claim", .options = pool_claim_options},
    {.name = "complete", .options = pool_complete_options}, {.name = "run", .options = pool_run_options}, {.name = NULL}};

static const struct command_option schedule_add_options[] = {
    EVERY, WORKFLOW, OPTION_TAKES("--pool", "pool", NULL, "Pool to add to or run"), OPTION_TAKES("--wake", "wake", NULL, "Wake to run"),
    OPTION_TAKES("--missed", "policy", "skip catch-up", "Missed-run policy"), OPTION_TAKES("--catch-up-limit", "count", NULL, "Missed slots to catch up"),
    OPTION("--reboot-recovery", "Opt into reboot entries"), INSTALL,
    OPTION_TAKES("--format", "format", "crontab systemd launchd all", "Timer entry format"), JSON, OPTIONS_END};
static const struct command_option schedule_install_options[] = {OPTION_TAKES("--format", "format", "crontab systemd launchd", "Timer entry format"), JSON, OPTIONS_END};
static const struct command_option schedule_status_options[] = {OPTION_TAKES("--format", "format", "crontab systemd launchd all", "Timer entry format"), JSON, OPTIONS_END};
static const struct command_option schedule_run_options[] = {OPTION_TAKES("--token", "token", NULL, "Explicit dedup token"), JSON, OPTIONS_END};
const struct command_entry schedule_commands[] = {
    {.name = "add", .options = schedule_add_options}, {.name = "install", .options = schedule_install_options}, {.name = "status", .options = schedule_status_options},
    {.name = "run-now", .options = schedule_run_options}, {.name = NULL}};

static const struct command_option wake_add_options[] = {
    OPTION_TAKES("--do", "instructions", NULL, "What the agent has to do"), OPTION_TAKES("--github", "kind", "pull-requests issues all", "Pull requests and issues"),
    OPTION_TAKES("--check", "command", NULL, "Command that prints events"), OPTION_TAKES("--from", "whom", "members everyone", "Whose pull requests and issues count"),
    EVERY, INSTALL, OPTION_TAKES("--profile", "profile", AGENTS, "Agent profile"), OPTION_TAKES("--per-day", "count", NULL, "Agents started in a day"),
    OPTION_TAKES("--at-once", "count", NULL, "Agents open at once"), JSON, OPTIONS_END};
static const struct command_option wake_send_options[] = {
    OPTION_TAKES("--id", "id", NULL, "Event ID"), OPTION_TAKES("--title", "title", NULL, "Event title"), OPTION_TAKES("--url", "url", NULL, "Event address"),
    OPTION_TAKES("--text", "text", NULL, "Event text"), OPTION_TAKES("--about", "about", NULL, "What the event is about"),
    OPTION_TAKES("--kind", "kind", NULL, "Kind of event"), OPTION_TAKES("--author", "author", NULL, "Who wrote it"), JSON, OPTIONS_END};
const struct command_entry wake_commands[] = {{.name = "add", .options = wake_add_options}, {.name = "send", .options = wake_send_options}, {.name = NULL}};
